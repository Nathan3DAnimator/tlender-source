// The stroke's screen-space filters (gpencil_stroke.c; test mode gpencil-traco). Included by test_gpencil.c.
#include "gpencil_stroke.h"

static float gpt_noise(uint32_t* rng) { // uniform in [0, 1)
    *rng ^= *rng << 13, *rng ^= *rng >> 17, *rng ^= *rng << 5;
    return (float)(*rng >> 8) * (1.0f / 16777216.0f);
}

// The distance from (x, y) to the polyline of p
static float gpt_poly_px(const GpInputSample* p, int n, float x, float y) {
    float best = 1e30f;
    for (int i = 0; i + 1 < n; i++) best = fminf(best, gpt_capsule_px(x, y, p[i].x, p[i].y, p[i + 1].x, p[i + 1].y));
    return best;
}

static void test_gpencil_stroke_filters(void) {
    printf("grease pencil: filtros do traço\n");
    // Stabilize Stroke: Blender's paint_smooth_stroke
    GpStabilizer st;
    gp_stabilizer_reset(&st);
    GpInputSample in = { 100, 100, 0.2f, 0 }, out = { 0 };
    CHECK(gp_stabilizer_step(&st, 40.0f, 0.9f, &in, &out) && out.x == 100 && out.y == 100 && out.pressure == 0.2f,
          "a primeira amostra passa como está");
    in = (GpInputSample){ 130, 120, 1.0f, 0.01f };
    CHECK(!gp_stabilizer_step(&st, 40.0f, 0.9f, &in, &out), "dentro do raio: nada");
    in = (GpInputSample){ 200, 160, 1.0f, 0.02f };
    CHECK(gp_stabilizer_step(&st, 40.0f, 0.9f, &in, &out) && fabsf(out.x - (0.1f * 200 + 0.9f * 100)) < 1e-5f &&
              fabsf(out.y - (0.1f * 160 + 0.9f * 100)) < 1e-5f && fabsf(out.pressure - (0.1f * 1.0f + 0.9f * 0.2f)) < 1e-5f &&
              out.t == 0.02f && st.last.x == out.x,
          "mix(amostra, anterior, fator): %g %g %g", out.x, out.y, out.pressure);
    GpInputSample keep = out;
    in = (GpInputSample){ keep.x + 39.0f, keep.y, 1.0f, 0.03f };
    CHECK(!gp_stabilizer_step(&st, 40.0f, 0.9f, &in, &out) && st.last.x == keep.x, "parado dentro do raio");
    gp_stabilizer_reset(&st);
    CHECK(gp_stabilizer_step(&st, 0.0f, 0.9f, &in, &out) && gp_stabilizer_step(&st, 0.0f, 0.9f, &in, &out) &&
              out.x == in.x && out.pressure == in.pressure,
          "raio 0: passa direto");
    // a 20 px zigzag under a 75 px radius stays within 2 px of its axis
    gp_stabilizer_reset(&st);
    float worst = 0.0f;
    int outs = 0;
    for (int i = 0; i < 2000; i++) {
        float phase = fmodf((float)i, 20.0f);
        in = (GpInputSample){ (float)i, 300.0f + (phase < 10.0f ? phase * 2.0f : 40.0f - phase * 2.0f) - 10.0f, 1.0f, 0 };
        if (i == 0) in.y = 300.0f;
        if (gp_stabilizer_step(&st, 75.0f, 0.9f, &in, &out)) outs++, worst = fmaxf(worst, fabsf(out.y - 300.0f));
    }
    CHECK(outs > 50 && worst <= 2.0f, "zigue-zague de 20 px sob 75: desvio %.2f px (%d saídas)", worst, outs);

    // Active Smoothing, one call per accepted sample, as the live stroke does
    enum { N = 400 };
    static GpInputSample p[N], raw[N];
    uint32_t rng = 0x9E3779B9u;
    for (int i = 0; i < N; i++) {
        float u1 = gpt_noise(&rng) + 1e-6f, u2 = gpt_noise(&rng);
        float gauss = sqrtf(-2.0f * logf(u1)) * cosf(6.2831853f * u2);
        raw[i] = (GpInputSample){ 3.0f * (float)i, 200.0f + 1.5f * gauss, 0.7f, 0 };
    }
    memcpy(p, raw, sizeof p);
    int bad_first = 0;
    for (int n = 1; n <= N; n++) {
        int from = n - 1 - GP_ACTIVE_SMOOTH_WINDOW;
        GpInputSample tip = p[n - 1], old = from > 0 ? p[from - 1] : p[0];
        int first = gp_active_smooth(p, n, from, 0.35f);
        bad_first += first < (from > 1 ? from : 1) || first > n;
        bad_first += memcmp(&tip, &p[n - 1], sizeof tip) != 0 || (from > 0 && memcmp(&old, &p[from - 1], sizeof old) != 0);
    }
    double e0 = 0, e1 = 0;
    for (int i = 0; i < N; i++) {
        e0 += (double)(raw[i].y - 200.0f) * (raw[i].y - 200.0f);
        e1 += (double)(p[i].y - 200.0f) * (p[i].y - 200.0f);
    }
    double cut = 1.0 - sqrt(e1 / e0);
    CHECK(!bad_first && cut >= 0.40 && memcmp(&p[0], &raw[0], sizeof p[0]) == 0 &&
              memcmp(&p[N - 1], &raw[N - 1], sizeof p[0]) == 0,
          "suavização ativa 0,35: tira %.0f%% do RMS (%d fora da janela)", cut * 100.0, bad_first);
    memcpy(p, raw, sizeof p);
    CHECK(gp_active_smooth(p, N, 1, 0.0f) == N && gp_active_smooth(p, 2, 0, 0.35f) == 2 && !memcmp(p, raw, sizeof p),
          "fator 0 ou 2 pontos: nada");
    // a Jacobi pass: the new values come from the old ones
    GpInputSample five[5] = { { 0, 0, 1, 0 }, { 1, 10, 1, 0 }, { 2, 0, 0, 0 }, { 3, 10, 1, 0 }, { 4, 0, 1, 0 } };
    CHECK(gp_active_smooth(five, 5, 0, 0.5f) == 1 && five[1].y == 5.0f && five[2].y == 5.0f && five[3].y == 5.0f &&
              five[2].pressure == 0.5f && five[1].pressure == 0.75f,
          "passada de Jacobi: %g %g %g", five[1].y, five[2].y, five[3].y);

    // Post-Processing: Smooth
    memcpy(p, raw, sizeof p);
    gp_smooth_stroke(p, N, 0.0f, 3);
    gp_smooth_stroke(p, N, 1.0f, 0);
    CHECK(!memcmp(p, raw, sizeof p), "Smooth desligado não muda");
    gp_smooth_stroke(p, N, 0.5f, 3);
    e1 = 0;
    for (int i = 0; i < N; i++) e1 += (double)(p[i].y - 200.0f) * (p[i].y - 200.0f);
    CHECK(e1 < e0 * 0.5 && !memcmp(&p[0], &raw[0], sizeof p[0]) && !memcmp(&p[N - 1], &raw[N - 1], sizeof p[0]),
          "Smooth: pontas fixas, ruído menor");
    GpInputSample two[5] = { { 0, 0, 1, 0 }, { 1, 10, 1, 0 }, { 2, 0, 1, 0 }, { 3, 10, 1, 0 }, { 4, 0, 1, 0 } };
    gp_smooth_stroke(two, 5, 0.5f, 2);
    CHECK(two[1].y == 3.75f && two[2].y == 5.0f && two[3].y == 3.75f, "duas passadas: %g %g %g", two[1].y, two[2].y, two[3].y);

    // Simplify: a circle, a straight line, a pressure ramp, the cost
    enum { M = 10000 };
    static GpInputSample c[M], s[M];
    static uint8_t kept[M];
    static int work[M];
    for (int i = 0; i < 1000; i++) {
        float a = 6.2831853f * (float)i / 999.0f;
        c[i] = (GpInputSample){ 400.0f + 200.0f * cosf(a), 300.0f + 200.0f * sinf(a), 1.0f, 0 };
    }
    int count = gp_simplify(c, 1000, 0.25f, 20.0f, true, true, kept, work);
    memcpy(s, c, sizeof c[0] * 1000);
    int compacted = gp_compact(s, 1000, kept);
    worst = 0.0f;
    for (int i = 0; i < 1000; i++) worst = fmaxf(worst, gpt_poly_px(s, compacted, c[i].x, c[i].y));
    CHECK(count == compacted && count >= 40 && count <= 120 && worst <= 0.3f && kept[0] && kept[999],
          "círculo: %d pontos, erro %.3f px", count, worst);
    for (int i = 0; i < 500; i++) c[i] = (GpInputSample){ 10.0f + (float)i, 20.0f + 0.5f * (float)i, 0.5f, 0 };
    CHECK(gp_simplify(c, 500, 0.4f, 20.0f, true, true, kept, work) == 2 && kept[0] && kept[499], "reta: 2 pontos");
    CHECK(gp_simplify(c, 500, 0.0f, 20.0f, true, true, kept, work) == 500, "tolerância 0: tudo fica");
    // flat pressure, then a ramp: the knee stays and every dropped point is within the tolerances
    for (int i = 0; i < 500; i++) c[i].pressure = i < 250 ? 0.2f : 0.2f + 0.8f * (float)(i - 250) / 249.0f;
    for (int on = 0; on < 2; on++) { // on the radius alone, then on the opacity alone
        count = gp_simplify(c, 500, 0.4f, 20.0f, on == 0, on == 1, kept, work);
        int a = 0;
        float err = 0.0f;
        for (int b = 1; b < 500; b++) {
            if (!kept[b]) continue;
            for (int i = a + 1; i < b; i++) {
                float u = (c[i].x - c[a].x) / (c[b].x - c[a].x);
                err = fmaxf(err, fabsf(c[i].pressure - (c[a].pressure + (c[b].pressure - c[a].pressure) * u)));
            }
            a = b;
        }
        CHECK(count > 2 && count <= 6 && err <= (on ? GP_SIMPLIFY_OPACITY_TOL : 0.4f / 20.0f) + 1e-5f,
              "rampa de pressão (%s): %d pontos, erro %.4f", on ? "opacidade" : "raio", count, err);
    }
    CHECK(gp_simplify(c, 500, 0.4f, 20.0f, false, false, kept, work) == 2, "pressão sem efeito: 2 pontos");
    CHECK(gp_simplify(c, 1, 0.4f, 20.0f, true, true, kept, work) == 1 &&
              gp_simplify(c, 2, 0.4f, 20.0f, true, true, kept, work) == 2 &&
              gp_simplify(c, 0, 0.4f, 20.0f, true, true, kept, work) == 0,
          "0, 1 e 2 pontos");
    for (int i = 0; i < M; i++) {
        float a = 0.004f * (float)i;
        c[i] = (GpInputSample){ 960.0f + (100.0f + 0.03f * (float)i) * cosf(a), 540.0f + (100.0f + 0.03f * (float)i) * sinf(a),
                                0.6f + 0.3f * sinf(0.01f * (float)i), 0 };
    }
    double best = 1e30;
    for (int run = 0; run < 5; run++) {
        double t0 = tl_time_seconds();
        count = gp_simplify(c, M, 0.4f, 20.0f, true, true, kept, work);
        memcpy(s, c, sizeof c);
        gp_compact(s, M, kept);
        double ms = (tl_time_seconds() - t0) * 1000.0;
        best = ms < best ? ms : best;
    }
    printf("    10 mil amostras: %.3f ms, %d pontos\n", best, count);
    CHECK(best <= 2.0, "simplificar 10 mil em %.3f ms (meta 2)", best);
}
