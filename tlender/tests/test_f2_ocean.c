// S15 (plan part 14): the FFT ocean, its LOD to the horizon, the boat's wake, the flattened FLIP tank. Included by
// test_core.c after test_liquid.c and test_f2_whitewater.c. Modes: "ocean" (this file's checks), "bench-ocean [w h]"
// (the health panel's line, tests/test_health.c k_vfx S15).

static void oc_settings(LiquidSettings* ls, int spectrum, float wind, float size, int n) {
    liquid_settings_defaults(ls, LIQ_OCEAN);
    ls->ocean_spectrum = (uint8_t)spectrum;
    ls->ocean_wind = wind;
    ls->ocean_size = size;
    ls->ocean_resolution = n;
    ls->ocean_small = 0.0f;
}

// The variance of the spectrum's Riemann sum over the tile's modes (what the heights' variance is in expectation)
static double oc_expected_var(const LiquidSettings* ls, float g) {
    OceanTile t;
    memset(&t, 0, sizeof t);
    double v = 0.0;
    if (ocean_tile_eval(&t, ls, g, 0.0f)) {
        size_t nn = (size_t)t.n * t.n;
        for (size_t i = 0; i < nn; i++) v += (double)t.h0[2 * i] * t.h0[2 * i] + (double)t.h0[2 * i + 1] * t.h0[2 * i + 1];
    }
    ocean_tile_free(&t);
    return 2.0 * v; // h(k) and its mirror both carry |h0|^2
}

static void test_f2_ocean_tile(void) {
    printf("-- S15: o bloco FFT (espectros, dispersão, espuma, LOD)\n");
    const float g = 9.81f;
    LiquidSettings ls;
    // Pierson-Moskowitz: the significant height of the tile against the formula (a big tile: the long waves are in it)
    float winds[3] = { 6.0f, 10.0f, 14.0f };
    for (int w = 0; w < 3; w++) {
        oc_settings(&ls, OCEAN_PIERSON_MOSKOWITZ, winds[w], winds[w] < 12.0f ? 400.0f : 800.0f, 256);
        OceanTile t;
        memset(&t, 0, sizeof t);
        double ms = 0.0;
        bool ok = ocean_tile_eval(&t, &ls, g, 0.0f);
        double t0 = tl_time_seconds();
        if (ok) ok = ocean_tile_eval(&t, &ls, g, 1.0f);
        ms = (tl_time_seconds() - t0) * 1000.0;
        float hs = ok ? ocean_tile_hs(&t) : 0.0f, pm = ocean_pm_hs(winds[w], g);
        double ev = oc_expected_var(&ls, g);
        float hs_exp = (float)(4.0 * sqrt(ev));
        printf("   PM, vento %.0f m/s, bloco %.0f m: Hs medida %.3f m, da soma dos modos %.3f m (Parseval), da fórmula %.3f m; o bloco em %.2f ms (256²)\n",
               winds[w], ls.ocean_size, hs, hs_exp, pm, ms);
        CHECK(ok && fabsf(hs_exp - pm) / pm < 0.12f, "PM %.0f m/s: a soma do espectro dá a altura da fórmula (%.3f x %.3f m)", winds[w], hs_exp, pm);
        CHECK(ok && fabsf(hs - pm) / pm < 0.25f, "PM %.0f m/s: a altura significativa do mar gerado (%.3f x %.3f m)", winds[w], hs, pm);
        ocean_tile_free(&t);
    }
    // Parseval: the heights' variance on the grid is the sum of the modes' energy (the FFT is right)
    oc_settings(&ls, OCEAN_JONSWAP, 12.0f, 300.0f, 128);
    OceanTile t;
    memset(&t, 0, sizeof t);
    ocean_tile_eval(&t, &ls, g, 3.7f);
    size_t nn = (size_t)t.n * t.n;
    double mean = 0.0, var = 0.0;
    for (size_t i = 0; i < nn; i++) mean += t.h[i];
    mean /= (double)nn;
    for (size_t i = 0; i < nn; i++) var += (t.h[i] - mean) * (t.h[i] - mean);
    var /= (double)nn;
    double modes = 0.0;
    for (int j = 0; j < t.n; j++)
        for (int i = 0; i < t.n; i++) {
            // |h~(k, t)|^2 at the time, from the same formula as the tile
            size_t id = (size_t)j * t.n + i, mid = (size_t)((t.n - j) % t.n) * t.n + (size_t)((t.n - i) % t.n);
            float w = t.omega[id], c = cosf(w * 3.7f), s = sinf(w * 3.7f);
            float ar = t.h0[2 * id], ai = t.h0[2 * id + 1], br = t.h0[2 * mid], bi = -t.h0[2 * mid + 1];
            float hr = ar * c + ai * s + br * c - bi * s, hi = ai * c - ar * s + br * s + bi * c;
            modes += (double)hr * hr + (double)hi * hi;
        }
    CHECK(fabs(var - modes) / modes < 0.01, "Parseval: variância das alturas %.5f m² = soma dos modos %.5f m² (a FFT está certa)", var, modes);
    // a single mode moves at the phase speed of deep water (the dispersion): one wave along x, sampled twice
    {
        LiquidSettings one;
        oc_settings(&one, OCEAN_PIERSON_MOSKOWITZ, 10.0f, 100.0f, 64);
        OceanTile u;
        memset(&u, 0, sizeof u);
        ocean_tile_eval(&u, &one, g, 0.0f); // the spectrum is kept for the same settings: replaced below
        // only the mode k = 4 * 2 pi / L along x (its mirror comes from the construction)
        int n = u.n;
        for (size_t i = 0; i < (size_t)n * n; i++) u.h0[2 * i] = u.h0[2 * i + 1] = 0.0f;
        u.h0[2 * 4] = 0.5f;
        float k = 4.0f * 2.0f * 3.14159265f / 100.0f, cph = sqrtf(g / k);
        float pos[2];
        for (int s2 = 0; s2 < 2; s2++) {
            float time = s2 * 1.0f;
            ocean_tile_eval(&u, &one, g, time);
            // the crest: the x of the largest height on the first row
            int best = 0;
            for (int i = 0; i < n; i++)
                if (u.h[i] > u.h[best]) best = i;
            pos[s2] = (float)best / (float)n * 100.0f;
        }
        float moved = pos[1] - pos[0];
        if (moved < 0) moved += 100.0f / 4.0f; // one wavelength is 25 m
        printf("   dispersão: a crista de uma onda de 25 m andou %.2f m em 1 s (água funda: %.2f m/s)\n", moved, cph);
        CHECK(fabsf(moved - cph) < 1.6f, "dispersão: uma onda de 25 m anda %.2f m em 1 s (água funda: %.2f m/s)", moved, cph);
        ocean_tile_free(&u);
    }
    // foam where the surface folds: none on a calm sea, some on a choppy one; more wind, more foam
    float foam_frac[2];
    for (int w = 0; w < 2; w++) {
        oc_settings(&ls, OCEAN_PIERSON_MOSKOWITZ, w ? 18.0f : 3.0f, 200.0f, 256);
        ls.ocean_choppiness = 1.5f;
        OceanTile f;
        memset(&f, 0, sizeof f);
        ocean_tile_eval(&f, &ls, g, 2.0f);
        size_t nf = 0, m = (size_t)f.n * f.n;
        for (size_t i = 0; i < m; i++) nf += f.mip[3][0][i] > 0.05f;
        foam_frac[w] = (float)nf / (float)m;
        ocean_tile_free(&f);
    }
    printf("   espuma (Jacobiano): %.2f%% do mar com vento de 3 m/s, %.2f%% com 18 m/s\n", 100.0f * foam_frac[0], 100.0f * foam_frac[1]);
    CHECK(foam_frac[0] < 0.001f && foam_frac[1] > 0.01f, "espuma só onde a superfície dobra: %.3f%% calmo, %.2f%% agitado", 100.0f * foam_frac[0],
          100.0f * foam_frac[1]);
    // the loop: the same sea after the period
    oc_settings(&ls, OCEAN_PIERSON_MOSKOWITZ, 10.0f, 200.0f, 64);
    ls.ocean_loop = 8.0f;
    OceanTile l0, l1;
    memset(&l0, 0, sizeof l0), memset(&l1, 0, sizeof l1);
    ocean_tile_eval(&l0, &ls, g, 1.25f);
    ocean_tile_eval(&l1, &ls, g, 9.25f);
    float dmax = 0.0f;
    for (size_t i = 0; i < (size_t)l0.n * l0.n; i++) dmax = fmaxf(dmax, fabsf(l0.h[i] - l1.h[i]));
    CHECK(dmax < 1e-3f, "repetir a cada 8 s: o mar em 1,25 s e em 9,25 s igual (maior diferença %.5f m)", dmax);
    ocean_tile_free(&l0), ocean_tile_free(&l1);
    // LOD: a footprint larger than the tile averages everything out (flat far away); the finest is the grid's value
    float near4[4], far4[4];
    ocean_tile_sample_lod(&t, 0.0f, 13.0f, 7.0f, near4);
    ocean_tile_sample_lod(&t, t.size * 2.0f, 13.0f, 7.0f, far4);
    CHECK(fabsf(far4[0] - (float)mean) < 1e-3f && fabsf(near4[0]) > 0.0f, "LOD: longe (pegada de 2 blocos) a média %.4f m; perto o valor do bloco %.3f m",
          far4[0], near4[0]);
    ocean_tile_free(&t);
}

static void test_f2_ocean_wake(void) {
    printf("-- S15: o rastro de Kelvin\n");
    const float g = 9.81f;
    // a boat going straight along +x at 6 m/s for 12 s (now at the origin)
    OceanWakePath p;
    memset(&p, 0, sizeof p);
    p.fps = 24.0f;
    p.count = 30 * 24;
    p.width = 3.0f;
    p.pos = malloc(sizeof(vec3) * (size_t)p.count);
    for (int k = 0; k < p.count; k++) p.pos[k] = v3(-6.0f * (float)k / p.fps, 0.0f, 0.0f);
    // the wake's height on arcs behind the boat: where it is not zero is inside the wedge
    int inside = 0, outside = 0, in_n = 0, out_n = 0;
    float half = 19.47f * 3.14159265f / 180.0f;
    double energy_in = 0.0, energy_out = 0.0;
    for (int r = 20; r <= 50; r += 5)
        for (int a = -40; a <= 40; a++) {
            float ang = (float)a * 3.14159265f / 180.0f;
            float x = -(float)r * cosf(ang), y = (float)r * sinf(ang);
            float h, f;
            ocean_wake_at(&p, 0.3f, 6.0f, g, x, y, &h, &f);
            if (fabsf(ang) < half - 0.06f) energy_in += h * h, in_n++, inside += fabsf(h) > 1e-4f;
            else if (fabsf(ang) > half + 0.08f) energy_out += h * h, out_n++, outside += fabsf(h) > 1e-4f;
        }
    printf("   barco a 6 m/s: dentro do ângulo de Kelvin (19,47°) %d de %d pontos com onda, fora %d de %d; energia média dentro %.2e, fora %.2e m²\n",
           inside, in_n, outside, out_n, in_n ? energy_in / in_n : 0.0, out_n ? energy_out / out_n : 0.0);
    CHECK(inside > in_n / 2 && outside == 0, "a onda fica dentro da cunha de 19,47° atrás do barco (%d dentro, %d fora)", inside, outside);
    // the transverse waves straight behind: the wavelength 2 pi U^2 / g (23,1 m at 6 m/s)
    float prev = 0.0f;
    int crossings = 0;
    float first = 0.0f, last = 0.0f;
    for (int i = 0; i <= 700; i++) {
        float x = -10.0f - (float)i * 0.1f, h, f;
        ocean_wake_at(&p, 0.3f, 15.0f, g, x, 0.01f, &h, &f);
        if (i && ((prev < 0.0f) != (h < 0.0f))) {
            if (!crossings) first = x;
            last = x;
            crossings++;
        }
        prev = h;
    }
    float lam = crossings > 1 ? 2.0f * fabsf(last - first) / (float)(crossings - 1) : 0.0f, lam_th = 2.0f * 3.14159265f * 36.0f / g;
    printf("   ondas transversais no eixo atrás do barco: comprimento %.1f m (Kelvin: 2 pi U^2 / g = %.1f m), %d cruzamentos do zero\n", lam, lam_th, crossings);
    CHECK(fabsf(lam - lam_th) / lam_th < 0.1f, "ondas transversais atrás do barco com o comprimento de Kelvin (%.1f m x %.1f m)", lam, lam_th);
    // foam: along the path, fading with the age
    float h0, f0, h1, f1, h2, f2;
    ocean_wake_at(&p, 0.3f, 6.0f, g, -5.0f, 0.0f, &h0, &f0);
    ocean_wake_at(&p, 0.3f, 6.0f, g, -40.0f, 0.0f, &h1, &f1);
    ocean_wake_at(&p, 0.3f, 6.0f, g, -5.0f, 15.0f, &h2, &f2);
    CHECK(f0 > 0.5f && f1 < f0 && f2 < 0.01f, "espuma no caminho logo atrás (%.2f), mais fraca longe (%.2f), nenhuma ao lado (%.3f)", f0, f1, f2);
    // a curved path bends the wake: a point straight behind the boat's present heading but off the old path gets none
    for (int k = 0; k < p.count; k++) {
        float t = (float)k / p.fps, ang = 0.5f * t / 12.0f * 3.14159265f; // turned 90 degrees over 12 s
        p.pos[k] = v3(-30.0f * sinf(ang), -30.0f + 30.0f * cosf(ang), 0.0f);
    }
    float hb, fb;
    ocean_wake_at(&p, 0.3f, 6.0f, g, p.pos[200].x, p.pos[200].y, &hb, &fb);
    float hn, fn;
    ocean_wake_at(&p, 0.3f, 6.0f, g, -60.0f, 0.0f, &hn, &fn);
    CHECK(fb > 0.1f && fn < 0.01f, "caminho em curva: espuma onde o barco passou (%.2f), nada onde não passou (%.3f)", fb, fn);
    free(p.pos);
}

// The ocean in a scene: the mesh to the horizon, the camera, the wake of a boat effector, the tank's hole
static void test_f2_ocean_scene(void) {
    printf("-- S15: o oceano na cena\n");
    static Scene s;
    scene_init_default(&s);
    for (int i = s.object_count - 1; i >= 0; i--) s.objects[i].selected = s.objects[i].type == OBJ_MESH;
    int freed[8];
    scene_delete_selected(&s, freed, 8);
    s.frame_start = 1, s.frame_end = 120;
    int oc = ocean_add(&s, v3(0, 0, 0));
    LiquidSettings* ls = oc >= 0 ? liquid_settings_of(&s, oc) : NULL;
    CHECK(ls && ls->role == LIQ_OCEAN && liquid_domain_count(&s) == 0, "Oceano: o plano com o modificador de papel Oceano (não é um domínio)");
    if (!ls) return;
    char buf[8192];
    liquid_params(ls, buf, sizeof buf);
    LiquidSettings dom;
    liquid_settings_defaults(&dom, LIQ_DOMAIN);
    char dbuf[8192];
    liquid_params(&dom, dbuf, sizeof dbuf);
    CHECK(strstr(buf, "ocean_wind=") && !strstr(dbuf, "ocean_") && !strstr(dbuf, "tank_in_ocean"), "os ajustes do oceano vão para o arquivo só no oceano");
    lqt_goto(&s, 1);
    const Mesh* m = object_eval_mesh(&s, &s.objects[oc]);
    OceanStats st;
    ocean_stats(&s, oc, &st);
    float rmax = 0.0f, zmin = 1e9f, zmax = -1e9f;
    for (uint32_t v = 0; m && v < m->vert_count; v++) {
        rmax = fmaxf(rmax, sqrtf(m->co[v].x * m->co[v].x + m->co[v].y * m->co[v].y));
        zmin = fminf(zmin, m->co[v].z), zmax = fmaxf(zmax, m->co[v].z);
    }
    printf("   malha: %d vértices, %d faces, até %.0f m do centro; z de %.2f a %.2f m; Hs %.2f m; FFT %.2f ms, vértices %.2f ms, malha %.2f ms, total %.2f ms\n",
           st.verts, st.faces, rmax, zmin, zmax, st.hs, st.ms_fft, st.ms_wake, st.ms_mesh, st.ms_total);
    CHECK(m && m->vert_count > 50000 && rmax > 4000.0f, "a malha vai até o horizonte (%.0f m, %u vértices)", rmax, m ? m->vert_count : 0);
    CHECK(zmax - zmin > 0.5f && zmax - zmin < 10.0f, "ondas de vento de 10 m/s: de %.2f a %.2f m", zmin, zmax);
    const MeshAttr* fa = m ? mesh_attr_find(m, "foam") : NULL;
    CHECK(fa != NULL, "a malha tem o atributo foam (para a Água com espuma)");
    // the waves move: another frame, another mesh
    float z1[2000];
    for (uint32_t v = 0; v < 2000; v++) z1[v] = m && v < m->vert_count ? m->co[v].z : 0.0f;
    lqt_goto(&s, 2);
    const Mesh* m2 = object_eval_mesh(&s, &s.objects[oc]);
    float d = 0.0f;
    for (uint32_t v = 0; m2 && v < m2->vert_count && v < 2000; v++) d = fmaxf(d, fabsf(m2->co[v].z - z1[v]));
    CHECK(d > 0.01f, "o mar anda de um quadro para o outro (até %.2f m)", d);
    // a boat (a liquid effector at the sea's level) going along +x leaves a wake
    int boat = scene_add_primitive(&s, PRIM_CUBE, v3(-40.0f, 0.0f, 0.3f));
    s.objects[boat].scale = v3(3.0f, 1.0f, 0.6f);
    s.objects[boat].loc = v3(-40.0f, 0.0f, 0.3f);
    anim_key_object(&s, boat, 1.0f, KEY_LOC, 0, 0);
    s.objects[boat].loc = v3(40.0f, 0.0f, 0.3f);
    anim_key_object(&s, boat, 241.0f, KEY_LOC, 0, 0);
    liquid_add(&s, boat, LIQ_EFFECTOR);
    s.frame_end = 240;
    ls = liquid_settings_of(&s, oc);
    ls->ocean_amplitude = 0.0f; // a flat sea: only the wake moves it
    lqt_goto(&s, 120);
    ocean_stats(&s, oc, &st);
    m = object_eval_mesh(&s, &s.objects[oc]);
    fa = mesh_attr_find(m, "foam");
    vec3 bp = object_world_pos(&s.objects[boat]);
    bp.z = 0.0f;
    float hb = 0.0f, ff = 0.0f, hside = 0.0f;
    for (uint32_t v = 0; m && v < m->vert_count; v++) {
        float dx = m->co[v].x - bp.x, dy = m->co[v].y - bp.y;
        if (dx < -5.0f && dx > -30.0f && fabsf(dy) < fabsf(dx) * 0.3f) hb = fmaxf(hb, fabsf(m->co[v].z));
        if (dx < -2.0f && dx > -10.0f && fabsf(dy) < 1.0f && fa) ff = fmaxf(ff, fa->data[v]);
        if (fabsf(dx) < 10.0f && fabsf(dy) > 25.0f && fabsf(dy) < 35.0f) hside = fmaxf(hside, fabsf(m->co[v].z));
    }
    printf("   barco a 8 m/s no quadro 120 (x = %.1f m): %d rastro(s); onda atrás até %.3f m, espuma atrás %.2f, ao lado (fora da cunha) %.4f m; vértices e rastro %.2f ms\n",
           bp.x, st.wakes, hb, ff, hside, st.ms_wake);
    CHECK(st.wakes == 1 && hb > 0.01f && ff > 0.3f && hside < 0.002f, "o barco deixa rastro (onda %.3f m e espuma %.2f atrás; %.4f m ao lado)", hb, ff, hside);
    // the tank: a liquid domain marked as in the ocean cuts a hole
    ls->ocean_amplitude = 1.0f;
    int tank = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, -0.5f));
    s.objects[tank].scale = v3(10.0f, 6.0f, 1.0f);
    int tm = liquid_add(&s, tank, LIQ_DOMAIN);
    s.mods.items[tm].liquid.tank_in_ocean = true;
    s.mods.items[tm].liquid.resolution = 16;
    lqt_goto(&s, 121);
    ocean_stats(&s, oc, &st);
    m = object_eval_mesh(&s, &s.objects[oc]);
    float zin = 0.0f;
    int faces_in = 0;
    for (uint32_t f = 0; m && f < m->face_count; f++) {
        vec3 c = v3(0, 0, 0);
        for (uint32_t k = 0; k < m->face_size[f]; k++) c = v3_add(c, m->co[m->loops[m->face_start[f] + k]]);
        c = v3_scale(c, 1.0f / (float)m->face_size[f]);
        if (fabsf(c.x) < 9.0f && fabsf(c.y) < 5.0f) faces_in++;
    }
    for (uint32_t v = 0; m && v < m->vert_count; v++)
        if (fabsf(m->co[v].x) < 10.05f && fabsf(m->co[v].y) < 6.05f) zin = fmaxf(zin, fabsf(m->co[v].z));
    CHECK(st.tanks == 1 && faces_in == 0, "o tanque abre um buraco no oceano (%d tanque, %d faces dentro)", st.tanks, faces_in);
    CHECK(zin < 0.05f, "o oceano fica plano na borda do tanque (até %.3f m)", zin);
    scene_clear(&s);
}

// Boat on the Ocean with the FLIP tank (the preset, the tank at 48 cells for the test's time): the boat enters the tank
// near frame 76; by frame 100 the liquid around the hull moves and throws whitewater, the ocean has the hole
static void test_f2_ocean_tank(void) {
    printf("-- S15: barco no oceano com o tanque FLIP\n");
    LiquidGpu* gpu = lqt_gpu();
    if (!gpu) {
        printf("   sem GPU: pulado\n");
        return;
    }
    LiquidGpu* keep = liquid_get_gpu();
    liquid_set_gpu(gpu);
    static Scene s;
    scene_init_default(&s);
    for (int i = s.object_count - 1; i >= 0; i--) s.objects[i].selected = s.objects[i].type == OBJ_MESH;
    int freed[8];
    scene_delete_selected(&s, freed, 8);
    int oc = ocean_boat_scene(&s, v3(0, 0, 0), true);
    int tank = -1;
    for (int i = 0; i < s.object_count; i++)
        if (liquid_is_domain(&s, i)) tank = i;
    LiquidSettings* ls = tank >= 0 ? liquid_settings_of(&s, tank) : NULL;
    CHECK(oc >= 0 && ls && ls->tank_in_ocean && ls->ww_gpu, "a predefinição faz o oceano, o barco e o tanque (no oceano, whitewater na GPU)");
    if (!ls) {
        liquid_set_gpu(keep);
        scene_clear(&s);
        return;
    }
    ls->resolution = 48;
    float vmax[2] = { 0, 0 };
    int ww[2] = { 0, 0 };
    double t0 = tl_time_seconds();
    for (int f = 1; f <= 100; f++) {
        lqt_goto(&s, f);
        if (f == 70 || f == 100) {
            LiquidStats st;
            liquid_stats(&s, tank, &st);
            ww[f == 100] = st.whitewater;
            const LqSim* sim = lq_domain_state_at(&s, tank, f);
            for (int p = 0; sim && p < sim->p.count; p++)
                vmax[f == 100] = fmaxf(vmax[f == 100], sqrtf(sim->p.vx[p] * sim->p.vx[p] + sim->p.vy[p] * sim->p.vy[p] + sim->p.vz[p] * sim->p.vz[p]));
        }
    }
    OceanStats ost;
    ocean_stats(&s, oc, &ost);
    printf("   100 quadros em %.1f s: no quadro 70 (barco fora do tanque) maior velocidade da água %.2f m/s e %d whitewater; no quadro 100 (dentro) %.2f m/s e %d; oceano com %d tanque\n",
           tl_time_seconds() - t0, vmax[0], ww[0], vmax[1], ww[1], ost.tanks);
    CHECK(ost.tanks == 1 && vmax[1] > vmax[0] + 1.0f && ww[1] > ww[0], "o barco entra no tanque e a água espirra em volta do casco (%.2f -> %.2f m/s, whitewater %d -> %d)",
          vmax[0], vmax[1], ww[0], ww[1]);
    liquid_set_gpu(keep);
    scene_clear(&s);
}

static void test_f2_ocean_all(void) {
    test_f2_ocean_tile();
    test_f2_ocean_wake();
    test_f2_ocean_scene();
    test_f2_ocean_tank();
}

// bench-ocean [w h]: the Boat on the Ocean as it is (no tank), frames 60..107: the ocean's evaluation per frame (FFT,
// the vertices with the wake, the mesh) and the Real-Time engine's final render of the frame (GPU ms per frame)
static int bench_ocean(int argc, char** argv) {
    int w = argc > 3 ? atoi(argv[2]) : 1280, h = argc > 3 ? atoi(argv[3]) : 720;
    char err[256] = "";
    g_gpu_ok = test_gpu_device(err, sizeof err);
    if (!g_gpu_ok) {
        printf("bench-ocean: sem GPU (%s)\n", err);
        return 1;
    }
    printf("bench-ocean: %s\n", g_gpu.name);
    static Scene s;
    scene_init_default(&s);
    for (int i = s.object_count - 1; i >= 0; i--) s.objects[i].selected = s.objects[i].type == OBJ_MESH;
    int freed[8];
    scene_delete_selected(&s, freed, 8);
    int oc = ocean_boat_scene(&s, v3(0, 0, 0), false);
    if (oc < 0) return 1;
    double eval = 0.0, fft = 0.0, verts = 0.0, mesh = 0.0;
    int n = 0;
    OceanStats st;
    for (int f = 1; f < 108; f++) {
        double t0 = tl_time_seconds();
        lqt_goto(&s, f);
        double t = (tl_time_seconds() - t0) * 1000.0;
        ocean_stats(&s, oc, &st);
        if (f >= 60) eval += t, fft += st.ms_fft, verts += st.ms_wake, mesh += st.ms_mesh, n++;
    }
    printf("  oceano: %d vértices, %d faces, Hs %.2f m, %d rastro; por quadro: avaliação da cena %.2f ms (FFT %.2f, vértices e rastro %.2f, malha %.2f)\n",
           st.verts, st.faces, st.hs, st.wakes, eval / n, fft / n, verts / n, mesh / n);
    s.render.res_x = w, s.render.res_y = h, s.render.res_percent = 100;
    s.render.engine = RENDER_ENGINE_REALTIME;
    s.render.rt.final_frames = 32;
    rt_test_device();
    RtJob* j = rt_job_start(&g_gpu, &s, NULL, err, sizeof err);
    if (!j) {
        printf("  Tempo real: %s\n", err);
        return 1;
    }
    while (rt_job_step(j)) {
    }
    RtJobTimes t;
    rt_job_times(j, &t);
    rt_job_free(j);
    printf("  Tempo real %d x %d: %.2f ms de GPU por quadro (preparo %.0f ms)\n", w, h, t.gpu_ms, t.prep_ms);
    printf("  S15: oceano com barco = %.2f ms por quadro (a avaliação %.2f ms + o Tempo real %.2f ms de GPU)\n", eval / n + t.gpu_ms, eval / n, t.gpu_ms);
    scene_clear(&s);
    return 0;
}
