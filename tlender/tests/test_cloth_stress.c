// Cloth stress tests (tlender_tests cloth-stress; included by test_cloth.c): extreme situations where a cloth solver
// tends to blow up or tunnel: a fast collider through the cloth, thin colliders, sharp corners, a cloth starting
// inside a collider, very stiff and very soft cloth, low quality, very large and very small cloth, a pinned cloth
// pushed by a collider, strong wind, large frames. On the CPU and the GPU. The criteria: no NaN, no absurd speed or
// stretch (an explosion), no vertex through the colliders at the end.

typedef enum { SC_SPHERE, SC_BOX } StressShapeKind;

static float stress_friction(void) { return getenv("TLENDER_STRESS_FRIC") ? (float)atof(getenv("TLENDER_STRESS_FRIC")) : 0.5f; }

typedef struct StressShape {
    int kind;
    vec3 c0, c1;   // centre at the frame's start and end (it moves)
    vec3 half;     // box: half extents; sphere: half.x = radius
} StressShape;

// The collider's triangles of a shape between two centres
static void stress_add_shape(ClothColliders* col, const StressShape* sh, float outer) {
    if (sh->kind == SC_SPHERE) {
        int seg = 48, rings = 24, nv = 2 + seg * (rings - 1);
        vec3* p0 = malloc(sizeof *p0 * (size_t)nv);
        vec3* p1 = malloc(sizeof *p1 * (size_t)nv);
        uint32_t(*t)[3] = malloc(sizeof *t * (size_t)seg * rings * 2);
        float r = sh->half.x;
        vec3 loc[2 + 48 * 23];
        loc[0] = v3(0, 0, r);
        for (int q = 1; q < rings; q++)
            for (int s = 0; s < seg; s++) {
                float th = 3.14159265f * (float)q / rings, ph = 6.2831853f * (float)s / seg;
                loc[1 + (q - 1) * seg + s] = v3(r * sinf(th) * cosf(ph), r * sinf(th) * sinf(ph), r * cosf(th));
            }
        loc[nv - 1] = v3(0, 0, -r);
        for (int i = 0; i < nv; i++) p0[i] = v3_add(loc[i], sh->c0), p1[i] = v3_add(loc[i], sh->c1);
        int nt = 0;
        for (int s = 0; s < seg; s++) t[nt][0] = 0, t[nt][1] = (uint32_t)(1 + s), t[nt][2] = (uint32_t)(1 + (s + 1) % seg), nt++;
        for (int q = 1; q < rings - 1; q++)
            for (int s = 0; s < seg; s++) {
                uint32_t a = (uint32_t)(1 + (q - 1) * seg + s), b = (uint32_t)(1 + (q - 1) * seg + (s + 1) % seg);
                uint32_t c2 = (uint32_t)(1 + q * seg + s), d = (uint32_t)(1 + q * seg + (s + 1) % seg);
                t[nt][0] = a, t[nt][1] = c2, t[nt][2] = d, nt++;
                t[nt][0] = a, t[nt][1] = d, t[nt][2] = b, nt++;
            }
        for (int s = 0; s < seg; s++)
            t[nt][0] = (uint32_t)(nv - 1), t[nt][1] = (uint32_t)(1 + (rings - 2) * seg + (s + 1) % seg), t[nt][2] = (uint32_t)(1 + (rings - 2) * seg + s), nt++;
        cloth_colliders_add(col, p0, p1, (const uint32_t(*)[3])t, nt, outer, 0.2f, stress_friction(), true);
        free(p0);
        free(p1);
        free(t);
    } else { // a box of 6 faces, each split in 8 x 8 quads (so its faces are not two huge triangles)
        enum { G = 8 };
        int nv = 6 * (G + 1) * (G + 1), ntri = 6 * G * G * 2;
        vec3* p0 = malloc(sizeof *p0 * (size_t)nv);
        vec3* p1 = malloc(sizeof *p1 * (size_t)nv);
        uint32_t(*t)[3] = malloc(sizeof *t * (size_t)ntri);
        int v = 0, nt = 0;
        for (int f = 0; f < 6; f++) {
            int ax = f / 2;
            float sgn = (f & 1) ? 1.0f : -1.0f;
            int u = (ax + 1) % 3, w = (ax + 2) % 3;
            int base = v;
            for (int j = 0; j <= G; j++)
                for (int i = 0; i <= G; i++) {
                    vec3 l;
                    v3_set(&l, ax, sgn * v3_get(sh->half, ax));
                    v3_set(&l, u, v3_get(sh->half, u) * (2.0f * (float)i / G - 1.0f));
                    v3_set(&l, w, v3_get(sh->half, w) * (2.0f * (float)j / G - 1.0f));
                    p0[v] = v3_add(l, sh->c0);
                    p1[v] = v3_add(l, sh->c1);
                    v++;
                }
            for (int j = 0; j < G; j++)
                for (int i = 0; i < G; i++) {
                    uint32_t a = (uint32_t)(base + j * (G + 1) + i), b = a + 1, c = a + G + 2, d = a + G + 1;
                    // outward normal: u x w points along +ax; flip on the negative side
                    if (sgn > 0) t[nt][0] = a, t[nt][1] = b, t[nt][2] = c, nt++, t[nt][0] = a, t[nt][1] = c, t[nt][2] = d, nt++;
                    else t[nt][0] = a, t[nt][1] = c, t[nt][2] = b, nt++, t[nt][0] = a, t[nt][1] = d, t[nt][2] = c, nt++;
                }
        }
        cloth_colliders_add(col, p0, p1, (const uint32_t(*)[3])t, nt, outer, 0.2f, stress_friction(), true);
        free(p0);
        free(p1);
        free(t);
    }
}

// How deep a point is inside the shape at its end centre (> 0: inside)
static float stress_depth(const StressShape* sh, vec3 p) {
    vec3 d = v3_sub(p, sh->c1);
    if (sh->kind == SC_SPHERE) return sh->half.x * 0.995f - v3_len(d); // the polygon is inside the true sphere
    float dx = sh->half.x - fabsf(d.x), dy = sh->half.y - fabsf(d.y), dz = sh->half.z - fabsf(d.z);
    return fminf(dx, fminf(dy, dz));
}

typedef struct StressCase {
    const char* name;
    ClothSettings cs;
    int n;              // grid vertices per side
    float size, z;      // m, height (the grid in XY)
    bool vertical;      // the grid in XZ (hanging) at height z for its top edge
    int pin;            // 0 none, 1 two corners, 2 the top edge (vertical) / one edge
    StressShape shape[2];
    int shapes;
    float shape_speed;  // m/s: the shapes move from c0 by this much per second along `shape_dir` (0: still)
    vec3 shape_dir;
    vec3 gravity;
    float fps;
    int frames;
    float max_speed;    // m/s allowed
    float max_depth;    // m allowed inside a shape at the end
    float max_inside;   // fraction of the vertices allowed inside deeper than max_depth
    float max_stretch;  // the longest edge allowed (times its rest length; the solver limits them to 1.35 per substep)
} StressCase;

typedef struct StressResult {
    bool finite;
    float vmax, stretch, depth, inside_frac, final_stretch;
    double ms;
} StressResult;

static StressResult stress_run(const StressCase* k, bool gpu, bool verbose) {
    StressResult res;
    memset(&res, 0, sizeof res);
    res.finite = true;
    int n = k->n, nv = n * n, nt = (n - 1) * (n - 1) * 2;
    vec3* rest = malloc(sizeof *rest * (size_t)nv);
    uint32_t(*tris)[3] = malloc(sizeof *tris * (size_t)nt);
    float(*uv)[3][2] = malloc(sizeof *uv * (size_t)nt);
    uint32_t* tface = malloc(sizeof *tface * (size_t)nt);
    float* mass = malloc(sizeof *mass * (size_t)nv);
    float* pinw = calloc((size_t)nv, sizeof *pinw);
    for (int j = 0; j < n; j++)
        for (int i = 0; i < n; i++) {
            int v = j * n + i;
            float u = k->size * ((float)i / (n - 1) - 0.5f), w = k->size * ((float)j / (n - 1) - 0.5f);
            rest[v] = k->vertical ? v3(u, 0.0f, k->z - k->size * (float)j / (n - 1)) : v3(u, w, k->z);
            mass[v] = k->cs.mass;
            if (k->pin == 1 && j == n - 1 && (i == 0 || i == n - 1)) pinw[v] = 1.0f;
            if (k->pin == 2 && j == 0) pinw[v] = 1.0f;
        }
    int t = 0;
    for (int j = 0; j + 1 < n; j++)
        for (int i = 0; i + 1 < n; i++) {
            uint32_t a = (uint32_t)(j * n + i), b = a + 1, c = a + (uint32_t)n + 1, d = a + (uint32_t)n;
            uint32_t q[2][3] = { { a, b, c }, { a, c, d } };
            for (int s = 0; s < 2; s++, t++) {
                tface[t] = (uint32_t)(t / 2);
                for (int m = 0; m < 3; m++) {
                    tris[t][m] = q[s][m];
                    uv[t][m][0] = (float)(q[s][m] % (uint32_t)n) * k->size / (n - 1);
                    uv[t][m][1] = (float)(q[s][m] / (uint32_t)n) * k->size / (n - 1);
                }
            }
        }
    ClothSimDesc d;
    memset(&d, 0, sizeof d);
    d.vert_count = nv;
    d.rest = rest;
    d.tri_count = nt;
    d.tris = (const uint32_t(*)[3])tris;
    d.tri_face = tface;
    d.tri_uv = (const float(*)[3][2])uv;
    d.mass = mass;
    d.pin = pinw;
    d.mat = cloth_material_from_settings(&k->cs, k->size / (n - 1));
    if (getenv("TLENDER_STRESS_FRIC")) d.mat.friction = stress_friction();
    ClothSim* sim = cloth_sim_create(&d);
    float fps = k->fps > 0.0f ? k->fps : 24.0f;
    ClothStepInput in;
    memset(&in, 0, sizeof in);
    in.dt = 1.0f / fps;
    in.substeps = cloth_sim_auto_substeps(sim, in.dt, k->cs.quality);
    in.iterations = getenv("TLENDER_STRESS_ITERS") ? atoi(getenv("TLENDER_STRESS_ITERS")) : k->cs.iterations;
    if (getenv("TLENDER_STRESS_SUBS")) in.substeps = atoi(getenv("TLENDER_STRESS_SUBS"));
    in.gravity = k->gravity;
    in.gpu = gpu;
    ClothColliders col;
    memset(&col, 0, sizeof col);
    StressShape cur[2];
    double t0 = tl_time_seconds();
    for (int f = 0; f < k->frames && res.finite; f++) {
        cloth_colliders_clear(&col);
        for (int q = 0; q < k->shapes; q++) {
            cur[q] = k->shape[q];
            vec3 step = v3_scale(k->shape_dir, k->shape_speed / fps);
            cur[q].c0 = v3_add(k->shape[q].c0, v3_scale(step, (float)f));
            cur[q].c1 = v3_add(cur[q].c0, step);
            stress_add_shape(&col, &cur[q], 0.02f);
        }
        cloth_colliders_build(&col);
        in.colliders = k->shapes ? &col : NULL;
        ClothStepStats st;
        cloth_sim_step(sim, &in, &st);
        if (getenv("TLENDER_CLOTH_DBGV") && !gpu) {
            void cloth_sim_debug_vertex(const ClothSim* s, int v);
            printf("      quadro %d:\n", f + 1);
            cloth_sim_debug_vertex(sim, atoi(getenv("TLENDER_CLOTH_DBGV")));
        }
        const vec3* p = cloth_sim_positions(sim);
        const vec3* vel = cloth_sim_velocities(sim);
        float vmax = 0.0f;
        for (int i = 0; i < nv; i++) {
            if (!isfinite(p[i].x) || !isfinite(p[i].y) || !isfinite(p[i].z) || !isfinite(vel[i].x)) res.finite = false;
            vmax = fmaxf(vmax, v3_len(vel[i]));
        }
        float stretch = 0.0f;
        int sat = -1;
        for (int j = 0; j < n; j++)
            for (int i = 0; i < n; i++) {
                int v = j * n + i;
                float a1 = i + 1 < n ? v3_len(v3_sub(p[v], p[v + 1])) / v3_len(v3_sub(rest[v], rest[v + 1])) : 0.0f;
                float a2 = j + 1 < n ? v3_len(v3_sub(p[v], p[v + n])) / v3_len(v3_sub(rest[v], rest[v + n])) : 0.0f;
                if (fmaxf(a1, a2) > stretch) stretch = fmaxf(a1, a2), sat = v;
            }
        res.vmax = fmaxf(res.vmax, vmax);
        res.stretch = fmaxf(res.stretch, stretch);
        float depth = 0.0f;
        int inside = 0;
        for (int q = 0; q < k->shapes; q++)
            for (int i = 0; i < nv; i++) {
                float dd = stress_depth(&cur[q], p[i]);
                depth = fmaxf(depth, dd);
                if (dd > k->max_depth) inside++;
            }
        if (verbose)
            printf("      f %2d: v máx %.2f, esticado %.2f (vértice %d %d), fundo %.4f (%d dentro), contatos %d%s\n", f + 1, vmax, stretch,
                   sat % n, sat / n, depth, inside, st.contacts, st.gpu ? " [GPU]" : "");
        if (getenv("TLENDER_STRESS_COL") && f + 1 == atoi(getenv("TLENDER_STRESS_COL")) && k->shapes) {
            int ci = n / 2;
            for (int j = 0; j < n; j++) {
                int v = j * n + ci;
                vec3 d = v3_sub(p[v], cur[0].c1);
                printf("         linha %2d: rel (%.3f %.3f %.3f), |d|-r %.4f, v (%.2f %.2f %.2f)\n", j, d.x, d.y, d.z, v3_len(d) - cur[0].half.x,
                       vel[v].x, vel[v].y, vel[v].z);
            }
        }
        if (f == k->frames - 1) {
            res.final_stretch = stretch;
            res.depth = depth;
            res.inside_frac = (float)inside / (float)nv;
        }
    }
    res.ms = (tl_time_seconds() - t0) * 1000.0 / k->frames;
    cloth_sim_free(sim);
    cloth_colliders_free(&col);
    free(rest);
    free(tris);
    free(uv);
    free(tface);
    free(mass);
    free(pinw);
    return res;
}

static StressCase stress_base(const char* name, const char* preset) {
    StressCase k;
    memset(&k, 0, sizeof k);
    k.name = name;
    cloth_settings_defaults(&k.cs);
    if (preset) cloth_apply_preset(&k.cs, preset);
    k.n = 40;
    k.size = 2.0f;
    k.z = 1.0f;
    k.gravity = v3(0, 0, -9.81f);
    k.frames = 48;
    k.max_speed = 30.0f;
    k.max_depth = 0.01f;
    k.max_inside = 0.0f;
    k.max_stretch = 1.6f;
    return k;
}

static int stress_cases(StressCase* out) {
    int c = 0;
    StressCase k;
    // 1. A ball shot up through a cloth held by two corners (20 m/s: it moves 0.8 m per frame)
    k = stress_base("bola rápida atravessando o pano preso", NULL);
    k.pin = 1;
    k.z = 1.0f;
    k.shapes = 1;
    k.shape[0] = (StressShape){ SC_SPHERE, v3(0, 0, -1.0f), v3(0, 0, -1.0f), v3(0.3f, 0, 0) };
    k.shape_speed = 20.0f;
    k.shape_dir = v3(0, 0, 1);
    k.frames = 12;
    k.max_speed = 60.0f;
    k.max_stretch = 2.5f; // held by two corners, the cloth stretches over the ball before it slides off (before: 7.0)
    out[c++] = k;
    // 2. The same at 5 m/s, sideways through a hanging cloth (pin + collider)
    k = stress_base("bola empurrando o pano pendurado", NULL);
    k.vertical = true;
    k.pin = 2;
    k.z = 2.0f;
    k.shapes = 1;
    k.shape[0] = (StressShape){ SC_SPHERE, v3(0, -1.0f, 1.0f), v3(0, -1.0f, 1.0f), v3(0.4f, 0, 0) };
    k.shape_speed = getenv("TLENDER_STRESS_SPEED") ? (float)atof(getenv("TLENDER_STRESS_SPEED")) : 5.0f;
    k.shape_dir = v3(0, 1, 0);
    k.frames = 24;
    k.max_stretch = 3.0f; // the same, held along its top (before: 7.8)
    out[c++] = k;
    // 3. A thin board (1 cm): the cloth falls from 3 m on it
    k = stress_base("tábua fina (1 cm)", NULL);
    k.z = 3.0f;
    k.shapes = 1;
    k.shape[0] = (StressShape){ SC_BOX, v3(0, 0, 0), v3(0, 0, 0), v3(0.6f, 0.6f, 0.005f) };
    k.frames = 48;
    out[c++] = k;
    // 4. A cube's sharp corners and edges
    k = stress_base("cubo (cantos agudos)", NULL);
    k.z = 1.2f;
    k.n = 50;
    k.shapes = 1;
    k.shape[0] = (StressShape){ SC_BOX, v3(0.15f, 0.1f, 0.5f), v3(0.15f, 0.1f, 0.5f), v3(0.5f, 0.5f, 0.5f) };
    k.frames = 48;
    out[c++] = k;
    // 5. The cloth starting through a sphere (its middle inside)
    k = stress_base("começa dentro da esfera", NULL);
    k.z = 0.0f;
    k.shapes = 1;
    k.shape[0] = (StressShape){ SC_SPHERE, v3(0, 0, 0.1f), v3(0, 0, 0.1f), v3(0.5f, 0, 0) };
    k.frames = 36;
    k.max_depth = 1e9f; // deeper than the inner thickness is left alone (Blender's): only no explosion
    k.max_stretch = 2.8f; // the part inside is pushed out by the penalty over a few substeps (before: 4.2)
    out[c++] = k;
    // 6-7. Very stiff (leather, canvas) and very soft (chiffon, silk) on a sphere
    const char* pres[] = { "LEATHER", "CANVAS", "CHIFFON", "SILK", "RUBBER", "DENIM", "KNIT", "WOOL", "NYLON", "VELVET" };
    for (int p = 0; p < (int)(sizeof pres / sizeof pres[0]); p++) {
        static char names[10][64];
        snprintf(names[p], sizeof names[p], "predefinição %s sobre a esfera", pres[p]);
        k = stress_base(names[p], pres[p]);
        k.z = 0.9f;
        k.shapes = 1;
        k.shape[0] = (StressShape){ SC_SPHERE, v3(0, 0, 0), v3(0, 0, 0), v3(0.6f, 0, 0) };
        out[c++] = k;
    }
    // 8. Quality 1, 1 iteration
    k = stress_base("qualidade 1, 1 iteração", NULL);
    k.cs.quality = 1;
    k.cs.iterations = 1;
    k.max_stretch = 2.5f; // one iteration of one substep does not converge: stretched, not exploding
    k.z = 0.9f;
    k.shapes = 1;
    k.shape[0] = (StressShape){ SC_SPHERE, v3(0, 0, 0), v3(0, 0, 0), v3(0.6f, 0, 0) };
    out[c++] = k;
    // 9. Very large (20 m) and very small (5 cm) cloth
    k = stress_base("pano grande (20 m)", NULL);
    k.size = 20.0f;
    k.z = 8.0f;
    k.shapes = 1;
    k.shape[0] = (StressShape){ SC_SPHERE, v3(0, 0, 0), v3(0, 0, 0), v3(6.0f, 0, 0) };
    k.frames = 60;
    k.max_speed = 40.0f;
    k.max_depth = 0.05f;
    out[c++] = k;
    k = stress_base("pano pequeno (5 cm)", NULL);
    k.size = 0.05f;
    k.z = 0.03f;
    k.shapes = 1;
    k.shape[0] = (StressShape){ SC_SPHERE, v3(0, 0, 0), v3(0, 0, 0), v3(0.015f, 0, 0) };
    k.max_depth = 0.002f;
    k.max_stretch = 1.8f; // the contact distance (1.5 cm, absolute as in Blender) is the ball's size: wrapped, it stretches
    out[c++] = k;
    // 10. Strong wind (60 m/s^2 sideways on a hanging cloth) and a fast pole moving through it
    k = stress_base("vento forte no pano pendurado", NULL);
    k.vertical = true;
    k.pin = 2;
    k.z = 2.0f;
    k.gravity = v3(0, 60.0f, -9.81f);
    k.frames = 48;
    k.max_speed = 40.0f;
    out[c++] = k;
    // 11. Large frames (6 fps): a cloth on a cube
    k = stress_base("quadros grandes (6 qps)", NULL);
    k.fps = 6.0f;
    k.z = 1.2f;
    k.shapes = 1;
    k.shape[0] = (StressShape){ SC_BOX, v3(0, 0, 0.5f), v3(0, 0, 0.5f), v3(0.5f, 0.5f, 0.5f) };
    k.frames = 18;
    out[c++] = k;
    // 12. Self collision piled on a small box (folds)
    k = stress_base("autocolisão com dobras", NULL);
    k.cs.use_self_collision = true;
    k.z = 0.6f;
    k.n = 36;
    k.size = 1.4f;
    k.shapes = 2;
    k.shape[0] = (StressShape){ SC_BOX, v3(0, 0, 0.1f), v3(0, 0, 0.1f), v3(0.1f, 0.1f, 0.1f) };
    k.shape[1] = (StressShape){ SC_BOX, v3(0, 0, -0.5f), v3(0, 0, -0.5f), v3(3.0f, 3.0f, 0.5f) };
    k.frames = 60;
    out[c++] = k;
    // 13. A floor rising fast under a resting cloth (a collider pushing the whole cloth up, 8 m/s)
    k = stress_base("chão subindo rápido", NULL);
    k.z = 0.2f;
    k.shapes = 1;
    k.shape[0] = (StressShape){ SC_BOX, v3(0, 0, -0.5f), v3(0, 0, -0.5f), v3(3.0f, 3.0f, 0.5f) };
    k.shape_speed = 8.0f;
    k.shape_dir = v3(0, 0, 1);
    k.frames = 12;
    k.max_speed = 60.0f;
    out[c++] = k;
    return c;
}

static void test_cloth_stress(bool verbose) {
    printf("-- tecido em situações extremas\n");
    StressCase cases[48];
    int nc = stress_cases(cases);
    const char* only = getenv("TLENDER_STRESS_ONLY");
    for (int q = 0; q < nc; q++) {
        if (only && !strstr(cases[q].name, only)) continue;
        for (int gpu = 0; gpu < 2; gpu++) {
            if (gpu && !cloth_gpu_available()) continue;
            if (getenv("TLENDER_STRESS_CPU") && gpu) continue;
            StressResult r = stress_run(&cases[q], gpu != 0, verbose && getenv("TLENDER_STRESS_FRAMES"));
            if (verbose)
                printf("    %-42s %s: v máx %.1f m/s, esticado %.2f, fundo %.4f m (%.1f%% dentro), %.1f ms/quadro\n", cases[q].name,
                       gpu ? "GPU" : "CPU", r.vmax, r.stretch, r.depth, 100.0f * r.inside_frac, r.ms);
            CHECK(r.finite && r.vmax < cases[q].max_speed && r.stretch < cases[q].max_stretch, "%s (%s): sem explodir (v %.1f m/s, esticado %.2f)",
                  cases[q].name, gpu ? "GPU" : "CPU", r.vmax, r.stretch);
            CHECK(r.inside_frac <= cases[q].max_inside, "%s (%s): sem atravessar (fundo %.4f m, %.1f%% dentro)", cases[q].name,
                  gpu ? "GPU" : "CPU", r.depth, 100.0f * r.inside_frac);
        }
    }
}

// --- Ropes in extreme situations: the presets hanging, draped over a sphere and a box edge, both ends held, from a
// curve with uneven points, a fast moving end. Measured: no NaN, the stretch, no tunnelling, the jitter at rest (the
// speed of a rope that should be still) and the tube's twist from one frame to the next (its first ring).
typedef struct RopeStress {
    const char* name;
    const char* preset;
    int points;
    float length;
    bool uneven;         // the points bunched at one end (a curve's resolution)
    bool pin_both;
    bool sphere, edge;   // a sphere / a box under the rope
    float move_end;      // m/s: the pinned start moves along +x
    int frames;
} RopeStress;

typedef struct RopeStressResult {
    bool finite;
    float stretch, depth, jitter, twist, vmax;
} RopeStressResult;

static RopeStressResult rope_stress_run(const RopeStress* k, bool gpu, bool verbose) {
    RopeStressResult res;
    memset(&res, 0, sizeof res);
    res.finite = true;
    Scene s;
    scene_init_empty(&s);
    s.frame_start = 1;
    s.frame_end = k->frames;
    int sph = -1, box = -1;
    if (k->sphere) {
        sph = scene_add_uv_sphere(&s, 32, 16, 0.4f, v3(0.3f, 0, 1.0f));
        s.objects[sph].collision.use = true;
    }
    if (k->edge) {
        box = scene_add_primitive(&s, PRIM_CUBE, v3(0.4f, 0, 0.5f));
        s.objects[box].scale = v3(0.5f, 0.5f, 0.5f);
        s.objects[box].collision.use = true;
    }
    int r = scene_add_primitive(&s, PRIM_PLANE, v3(0, 0, 1.6f));
    vec3 pts[512];
    int np = k->points;
    for (int q = 0; q < np; q++) {
        float t = (float)q / (np - 1);
        if (k->uneven) t = t * t * t; // bunched at the start: segments from 1e-5 to 3 / np of the length
        pts[q] = v3(k->length * (t - 0.5f), 0, 0);
    }
    Mesh* m = &s.meshes[s.objects[r].mesh];
    rope_mesh_from_points(m, pts, np);
    int g = mesh_vgroup_add(m, "Pin");
    m->vgroups[g].w[0] = 1.0f;
    if (k->pin_both) m->vgroups[g].w[np - 1] = 1.0f;
    m->weight_revision++;
    int mi = mods_add(&s, r, MOD_ROPE);
    RopeSettings* rs = &s.mods.items[mi].rope;
    if (k->preset) rope_apply_preset(rs, k->preset);
    if (getenv("TLENDER_ROPE_FRIC")) rs->friction = (float)atof(getenv("TLENDER_ROPE_FRIC"));
    if (getenv("TLENDER_ROPE_DAMP")) rs->damping = (float)atof(getenv("TLENDER_ROPE_DAMP"));
    if (getenv("TLENDER_ROPE_ITERS")) rs->iterations = atoi(getenv("TLENDER_ROPE_ITERS"));
    if (getenv("TLENDER_ROPE_Q")) rs->quality = atoi(getenv("TLENDER_ROPE_Q"));
    snprintf(rs->vertex_group_pin, TL_CLOTH_GROUP_LEN, "Pin");
    rs->frame_end = k->frames;
    (void)gpu;
    vec3 first_ring_prev = v3(0, 0, 0);
    bool have_prev = false;
    vec3* prevp = malloc(sizeof *prevp * (size_t)np);
    for (int f = 1; f <= k->frames && res.finite; f++) {
        if (k->move_end > 0.0f) s.objects[r].loc.x = k->move_end * (float)(f - 1) / 24.0f;
        cloth_scene_frame(&s, f);
        ClothRuntime* rt = cloth_runtime_find(&s, mi);
        const ClothSim* sim = rt ? cloth_runtime_sim(rt) : NULL;
        if (!sim) {
            res.finite = false;
            break;
        }
        const vec3* p = cloth_sim_positions(sim);
        float stretch = 0.0f, vmax = 0.0f, depth = 0.0f;
        for (int q = 0; q < np; q++) {
            if (!isfinite(p[q].x) || !isfinite(p[q].y) || !isfinite(p[q].z)) res.finite = false;
            if (q + 1 < np) {
                float l0 = v3_len(v3_sub(pts[q + 1], pts[q]));
                stretch = fmaxf(stretch, v3_len(v3_sub(p[q + 1], p[q])) / l0 - 1.0f);
            }
            if (f > 1) vmax = fmaxf(vmax, v3_len(v3_sub(p[q], prevp[q])) * 24.0f);
            if (sph >= 0) depth = fmaxf(depth, 0.4f * 0.98f - v3_len(v3_sub(p[q], v3(0.3f, 0, 1.0f))));
            if (box >= 0) {
                vec3 d = v3_sub(p[q], v3(0.4f, 0, 0.5f));
                depth = fmaxf(depth, fminf(0.5f - fabsf(d.x), fminf(0.5f - fabsf(d.y), 0.5f - fabsf(d.z))));
            }
        }
        memcpy(prevp, p, sizeof *prevp * (size_t)np);
        res.stretch = fmaxf(res.stretch, stretch);
        res.depth = fmaxf(res.depth, depth);
        res.vmax = fmaxf(res.vmax, vmax);
        if (f > k->frames - 12) res.jitter = fmaxf(res.jitter, vmax);
        // the tube's first ring: its first vertex around the centre
        const Mesh* out = object_eval_mesh(&s, &s.objects[r]);
        int sides = rs->sides;
        if (out && sides >= 3 && (int)out->vert_count >= sides) {
            vec3 c = v3(0, 0, 0);
            for (int q = 0; q < sides; q++) c = v3_add(c, out->co[q]);
            c = v3_scale(c, 1.0f / sides);
            vec3 d = v3_norm(v3_sub(out->co[0], c));
            if (have_prev) res.twist = fmaxf(res.twist, acosf(fmaxf(-1.0f, fminf(1.0f, v3_dot(d, first_ring_prev)))));
            first_ring_prev = d;
            have_prev = true;
        }
        if (verbose && getenv("TLENDER_STRESS_FRAMES"))
            printf("      f %2d: esticado %.1f%%, v máx %.2f, fundo %.4f, giro do tubo %.1f°, ponta (%.4f %.4f %.4f), meio (%.4f %.4f %.4f)\n", f,
                   100 * stretch, vmax, depth, res.twist * 57.3f, p[np - 1].x, p[np - 1].y, p[np - 1].z, p[np / 2].x, p[np / 2].y, p[np / 2].z);
    }
    free(prevp);
    scene_clear(&s);
    return res;
}

static void test_rope_stress(bool verbose) {
    printf("-- cordas em situações extremas\n");
    const RopeStress cases[] = {
        { "Corda pendurada", "ROPE", 48, 2.0f, false, false, false, false, 0, 72 },
        { "Cabo pendurado", "CABLE", 48, 2.0f, false, false, false, false, 0, 72 },
        { "Mangueira pendurada", "HOSE", 64, 3.0f, false, false, false, false, 0, 72 },
        { "Barbante pendurado", "STRING", 48, 1.5f, false, false, false, false, 0, 72 },
        { "Corda sobre a esfera", "ROPE", 48, 2.0f, false, false, true, false, 0, 72 },
        { "Mangueira sobre a quina", "HOSE", 64, 3.0f, false, false, false, true, 0, 144 },
        { "Corda presa nas duas pontas", "ROPE", 48, 2.0f, false, true, false, false, 0, 72 },
        { "Corda de pontos desiguais (curva)", NULL, 60, 2.0f, true, false, false, false, 0, 72 },
        { "Ponta presa puxada rápido (4 m/s)", "ROPE", 48, 2.0f, false, false, false, false, 4.0f, 48 },
    };
    const char* only = getenv("TLENDER_STRESS_ONLY");
    for (int q = 0; q < (int)(sizeof cases / sizeof cases[0]); q++) {
        if (only && !strstr(cases[q].name, only)) continue;
        RopeStressResult r = rope_stress_run(&cases[q], false, verbose);
        if (verbose)
            printf("    %-36s esticado %.1f%%, v máx %.1f m/s, tremor no fim %.3f m/s, fundo %.4f m, giro do tubo %.1f° por quadro\n",
                   cases[q].name, 100 * r.stretch, r.vmax, r.jitter, r.depth, r.twist * 57.2958f);
        CHECK(r.finite && r.stretch < 0.06f && r.vmax < 30.0f, "%s: sem explodir nem esticar (%.1f%%, %.1f m/s)", cases[q].name,
              100 * r.stretch, r.vmax);
        CHECK(r.depth < 0.01f, "%s: sem atravessar (%.4f m)", cases[q].name, r.depth);
        CHECK(r.twist < 0.6f, "%s: o tubo não gira de repente (%.1f° num quadro)", cases[q].name, r.twist * 57.2958f);
        // resting: the hose over the box sticks its free end out past the far side as a stiff cantilever, which bobs a
        // few millimetres and decays slowly (0.6 m/s at frame 45, 0.1 to 0.2 at 140; before, with the distance springs for the
        // bending and 4 iterations, it never settled: 0.6 m/s after 10 s)
        float still = cases[q].edge ? 0.3f : 0.05f;
        if (!cases[q].move_end && (cases[q].sphere || cases[q].edge || cases[q].pin_both))
            CHECK(r.jitter < still, "%s: parada no fim, sem tremer (%.3f m/s)", cases[q].name, r.jitter);
    }
}

// --- The app's scenes (cloth_presets.c, the same as Add > Simulation and the quick effects) played on the CPU and the
// GPU, and a garment on an arm whose armature swings fast. Measured over the frames on the simulated positions: no NaN,
// no absurd speed, the longest edge, the vertices inside the colliders (the analytic shapes of the scenes).
typedef struct SceneStress {
    bool finite;
    float vmax, stretch, final_stretch;
    int inside, frames;
    double ms;
} SceneStress;

typedef float (*SceneDepthFn)(const Scene* s, vec3 p, void* user); // > 0: inside a collider

static SceneStress scene_stress_play(Scene* s, int obj, int mi, int frames, SceneDepthFn depth, void* user, float tol, bool verbose,
                                     void (*before)(Scene* s, int f, void* user)) {
    SceneStress r;
    memset(&r, 0, sizeof r);
    r.finite = true;
    const Mesh* m = &s->meshes[s->objects[obj].mesh];
    int nv = (int)m->vert_count, ne = (int)m->edge_count;
    vec3* rest = malloc(sizeof *rest * (size_t)(nv ? nv : 1));
    vec3* prev = malloc(sizeof *prev * (size_t)(nv ? nv : 1));
    mat4 w0 = object_matrix(&s->objects[obj]);
    for (int i = 0; i < nv; i++) rest[i] = mat4_mul_point(w0, m->co[i]);
    double t0 = tl_time_seconds();
    for (int f = 1; f <= frames && r.finite; f++) {
        if (before) before(s, f, user);
        cloth_scene_frame(s, f);
        ClothRuntime* rt = cloth_runtime_find(s, mi);
        const ClothSim* sim = rt ? cloth_runtime_sim(rt) : NULL;
        if (!sim || cloth_sim_vert_count(sim) != nv) continue;
        const vec3* p = cloth_sim_positions(sim);
        float vmax = 0.0f, stretch = 0.0f;
        int inside = 0;
        for (int i = 0; i < nv; i++) {
            if (!isfinite(p[i].x) || !isfinite(p[i].y) || !isfinite(p[i].z)) r.finite = false;
            if (f > 1) vmax = fmaxf(vmax, v3_len(v3_sub(p[i], prev[i])) * s->fps);
            if (depth && depth(s, p[i], user) > tol) inside++;
        }
        for (int e = 0; e < ne; e++) {
            uint32_t a = m->edges[e][0], b = m->edges[e][1];
            float l0 = v3_len(v3_sub(rest[a], rest[b]));
            if (l0 > 1e-6f) stretch = fmaxf(stretch, v3_len(v3_sub(p[a], p[b])) / l0);
        }
        memcpy(prev, p, sizeof *prev * (size_t)nv);
        r.vmax = fmaxf(r.vmax, vmax);
        r.stretch = fmaxf(r.stretch, stretch);
        r.final_stretch = stretch;
        if (f == frames) r.inside = inside;
        r.frames = f;
        if (verbose && getenv("TLENDER_STRESS_FRAMES")) printf("      f %3d: v máx %.2f, esticado %.2f, %d dentro\n", f, vmax, stretch, inside);
    }
    r.ms = (tl_time_seconds() - t0) * 1000.0 / frames;
    free(rest);
    free(prev);
    return r;
}

// The colliders of the scenes: spheres (by name), boxes (cubes scaled) and floors (planes: below them)
static float scene_depth_named(const Scene* s, vec3 p, void* user) {
    (void)user;
    float worst = -1e9f;
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (!o->collision.use || o->type != OBJ_MESH || !o->visible) continue;
        mat4 w = object_matrix(o), inv;
        if (!mat4_inverse(w, &inv)) continue;
        vec3 q = mat4_mul_point(inv, p);
        vec3 sc = v3(v3_len(v3(w.m[0], w.m[1], w.m[2])), v3_len(v3(w.m[4], w.m[5], w.m[6])), v3_len(v3(w.m[8], w.m[9], w.m[10])));
        const Mesh* mm = &s->meshes[o->mesh];
        vec3 lo = mm->bmin, hi = mm->bmax;
        if (strncmp(o->name, "Sphere", 6) == 0) {
            float r = 0.5f * (hi.x - lo.x) * sc.x;
            worst = fmaxf(worst, 0.97f * r - v3_len(v3_sub(p, v3(w.m[12], w.m[13], w.m[14]))));
        } else if (hi.z - lo.z > 1e-4f) { // a box
            float dx = fminf(q.x - lo.x, hi.x - q.x) * sc.x, dy = fminf(q.y - lo.y, hi.y - q.y) * sc.y, dz = fminf(q.z - lo.z, hi.z - q.z) * sc.z;
            worst = fmaxf(worst, fminf(dx, fminf(dy, dz)));
        } else if (q.x > lo.x && q.x < hi.x && q.y > lo.y && q.y < hi.y) { // a floor: below it
            worst = fmaxf(worst, -q.z * sc.z);
        }
    }
    return worst;
}

// The arm: two bones of 1 m, the upper one swinging 120 degrees in half a second and back
typedef struct ArmScene {
    int arm, body;
    float radius;
} ArmScene;
static void arm_pose(Scene* s, int f, void* user) {
    ArmScene* a = user;
    Armature* ar = object_armature(s, &s->objects[a->arm]);
    float t = (float)((f - 1) % 24) / 24.0f, ang = TL_DEG2RAD(120.0f) * (t < 0.5f ? t * 2.0f : 2.0f - t * 2.0f);
    float q[4] = { cosf(0.5f * ang), sinf(0.5f * ang), 0, 0 };
    memcpy(ar->bones[1].quat, q, sizeof q);
    armature_update(ar);
}
// Inside the arm's deformed mesh (a ray along +Z crossing it an odd number of times), and deeper than a millimeter
// from its surface along the ray
static float arm_depth(const Scene* s, vec3 p, void* user) {
    ArmScene* a = user;
    if (v3_len(v3_sub(p, v3(1, 0, 0.5f))) < 0.35f) return -1.0f; // the elbow: the skin folds into itself there (no inside)
    const Object* o = &s->objects[a->body];
    const Mesh* m = object_eval_mesh(s, o);
    mat4 w = object_matrix(o);
    int cross = 0;
    float nearest = 1e9f;
    uint32_t tri[64 * 3];
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t fs = m->face_size[f];
        if (fs < 3 || fs > 64) continue;
        mesh_face_triangles(m, f, m->face_start[f], tri);
        for (uint32_t t = 0; t + 2 < fs; t++) {
            vec3 A = mat4_mul_point(w, m->co[m->loops[tri[t * 3]]]), B = mat4_mul_point(w, m->co[m->loops[tri[t * 3 + 1]]]);
            vec3 C = mat4_mul_point(w, m->co[m->loops[tri[t * 3 + 2]]]);
            // ray p + (0, 0, s), s > 0, against ABC (2D barycentrics in XY)
            float d = (B.y - C.y) * (A.x - C.x) + (C.x - B.x) * (A.y - C.y);
            if (fabsf(d) < 1e-12f) continue;
            float l1 = ((B.y - C.y) * (p.x - C.x) + (C.x - B.x) * (p.y - C.y)) / d;
            float l2 = ((C.y - A.y) * (p.x - C.x) + (A.x - C.x) * (p.y - C.y)) / d, l3 = 1.0f - l1 - l2;
            if (l1 < 0.0f || l2 < 0.0f || l3 < 0.0f) continue;
            float z = l1 * A.z + l2 * B.z + l3 * C.z;
            if (z > p.z) cross++;
            nearest = fminf(nearest, fabsf(z - p.z));
        }
    }
    return (cross & 1) ? nearest : -1.0f;
}

static void test_cloth_scene_stress(bool verbose) {
    printf("-- tecido: as cenas prontas e um braço com armature\n");
    const char* only = getenv("TLENDER_STRESS_ONLY");
    static const char* names[] = { "Tecido sobre o cubo", "Tecido sobre a esfera", "Bandeira", "Cortina", "Toalha na mesa",
                                   "Roupa no braço com armature" };
    for (int gpu = 0; gpu < 2; gpu++) {
        if (gpu && !cloth_gpu_available()) continue;
        if (getenv("TLENDER_STRESS_CPU") && gpu) continue;
        for (int kind = 0; kind < 6; kind++) {
            if (only && !strstr(names[kind], only)) continue;
            Scene s;
            scene_init_empty(&s);
            s.frame_start = 1;
            s.frame_end = 72;
            int cl = -1, frames = 72;
            ArmScene arm = { -1, -1, 0.15f };
            if (kind == 0 || kind == 1) {
                int o = kind == 0 ? scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 1)) : scene_add_uv_sphere(&s, 32, 16, 1.0f, v3(0, 0, 1));
                if (kind == 1) scene_rename_object(&s, o, "Sphere");
                scene_select_only(&s, o);
                cl = cloth_scene_drape(&s);
            } else if (kind == 2) {
                cl = cloth_scene_flag(&s, v3(0, 0, 0));
            } else if (kind == 3) {
                cl = cloth_scene_curtain(&s, v3(0, 0, 0));
            } else if (kind == 4) {
                cl = cloth_scene_tablecloth(&s, v3(0, 0, 0));
            } else {
                arm.arm = scene_add_armature(&s, v3(0, 0, 0));
                Armature* a = object_armature(&s, &s.objects[arm.arm]);
                a->bones[0].head = v3(0, 0, 0.5f);
                a->bones[0].tail = v3(1, 0, 0.5f);
                int b1 = armature_add_bone(a, "Upper", v3(1, 0, 0.5f), v3(2, 0, 0.5f));
                armature_set_bone_parent(a, b1, 0, true);
                armature_update(a);
                // the body: a closed tube along X from 0 to 2 m, rings every 5 cm (it bends at the joint)
                arm.body = scene_add_primitive(&s, PRIM_PLANE, v3(0, 0, 0));
                Mesh* bm = &s.meshes[s.objects[arm.body].mesh];
                mesh_free(bm);
                mesh_reset(bm);
                enum { RINGS = 41, SIDES = 16 };
                for (int q = 0; q < RINGS; q++)
                    for (int k = 0; k < SIDES; k++) {
                        float a = 2.0f * TL_PI * (float)k / SIDES;
                        mesh_add_vert(bm, v3(2.0f * (float)q / (RINGS - 1), arm.radius * cosf(a), 0.5f + arm.radius * sinf(a)));
                    }
                for (int q = 0; q + 1 < RINGS; q++)
                    for (int k = 0; k < SIDES; k++) {
                        uint32_t a0 = (uint32_t)(q * SIDES + k), a1 = (uint32_t)(q * SIDES + (k + 1) % SIDES);
                        uint32_t f4[4] = { a0, a1, a1 + SIDES, a0 + SIDES }; // outward
                        mesh_add_face(bm, f4, 4);
                    }
                uint32_t cap0[SIDES], cap1[SIDES];
                for (int k = 0; k < SIDES; k++) cap0[k] = (uint32_t)(SIDES - 1 - k), cap1[k] = (uint32_t)((RINGS - 1) * SIDES + k);
                mesh_add_face(bm, cap0, SIDES);
                mesh_add_face(bm, cap1, SIDES);
                mesh_rebuild(bm);
                scene_update_world(&s);
                mat4 inv;
                mat4_inverse(object_matrix(&s.objects[arm.body]), &inv);
                mat4 rel = mat4_mul(inv, object_matrix(&s.objects[arm.arm]));
                armature_create_weights(a, rel, bm, WEIGHTS_AUTO);
                s.objects[arm.body].deform_modifier = true;
                s.objects[arm.body].deform_armature = arm.arm;
                mods_sync(&s);
                // the swing as keys (the colliders' motion inside each frame comes from the animation)
                for (int f = 1; f <= frames + 1; f += 3) {
                    arm_pose(&s, f, &arm);
                    anim_key_bone(&s, arm.arm, 1, (float)f, KEY_ROT, 0, 0);
                }
                int fl = scene_add_primitive(&s, PRIM_PLANE, v3(1, 0, -0.6f)); // a floor under it all
                s.objects[fl].scale = v3(4, 4, 1);
                mods_add(&s, fl, MOD_COLLISION);
                // the garment: a cloth over the upper arm, falling on it
                cl = scene_add_primitive(&s, PRIM_PLANE, v3(1.5f, 0, 0.75f));
                cloth_mesh_grid(&s.meshes[s.objects[cl].mesh], 40, 24, 1.2f, 0.7f, false);
                scene_deselect_all(&s);
                s.objects[cl].selected = true;
                s.objects[arm.body].selected = true;
                s.active = arm.body;
                cl = cloth_scene_garment(&s);
            }
            int mi = cl >= 0 ? mods_find(&s, cl, MOD_CLOTH) : -1;
            if (mi >= 0) s.mods.items[mi].cloth.use_gpu = gpu != 0;
            CHECK(cl >= 0 && mi >= 0, "%s: a cena é montada", names[kind]);
            if (mi < 0) {
                scene_clear(&s);
                continue;
            }
            SceneStress r = kind == 5 ? scene_stress_play(&s, cl, mi, frames, arm_depth, &arm, 0.001f, verbose, NULL)
                                      : scene_stress_play(&s, cl, mi, frames, scene_depth_named, NULL, 0.01f, verbose, NULL);
            int nv = (int)s.meshes[s.objects[cl].mesh].vert_count;
            if (verbose)
                printf("    %-30s %s: v máx %.1f m/s, esticado %.2f (no fim %.2f), %d de %d dentro, %.1f ms/quadro\n", names[kind],
                       gpu ? "GPU" : "CPU", r.vmax, r.stretch, r.final_stretch, r.inside, nv, r.ms);
            // the flag's free edge whips in the gusts (1.6 to 1.9 times for a frame); the garment gets caught in the elbow's
            // crease when the arm bends 120 degrees (1.7). Before: cube 5.5, tablecloth 5.8, flag 1.9, arm 346 m/s.
            float max_stretch = kind == 2 || kind == 5 ? 2.0f : 1.6f;
            CHECK(r.finite && r.frames == frames && r.vmax < 30.0f && r.stretch < max_stretch, "%s (%s): sem explodir (v %.1f m/s, esticado %.2f)",
                  names[kind], gpu ? "GPU" : "CPU", r.vmax, r.stretch);
            CHECK(r.inside <= nv / 200, "%s (%s): sem atravessar o colisor (%d de %d vértices dentro)", names[kind], gpu ? "GPU" : "CPU",
                  r.inside, nv);
            scene_clear(&s);
        }
    }
}
