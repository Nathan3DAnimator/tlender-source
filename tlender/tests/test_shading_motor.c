// The shading engine wave (2026-11-14, notas-dev/motor-de-shading.md): Toon BSDF, Metallic BSDF (F82 Tint and physical
// conductor), Refraction BSDF, the Glass's anisotropy and thin film, the Principled's transmission dispersion and the
// Layer Shader. The kernel's pieces, energy (white furnaces), against Cycles 5.3 (tests/data/shading_motor/
// cycles_motor.txt from tools/cycles_motor.py) on the CPU and the GPU, CPU x GPU, the Real-Time engine against the path
// tracer, the extended module's flag, the .tlend and the .blend (tools/motor_blend.py). Included by test_core.c after
// test_shading_s1.c (its helpers). `tlender_tests shading-motor`.

// --- The kernel's pieces ---

static void test_motor_kernel(void) {
    printf("shading-motor: kernel (condutor, toon, dispersão)\n");
    // the conductor's Fresnel: ((n - 1)^2 + k^2) / ((n + 1)^2 + k^2) at normal incidence, 1 at grazing, between
    vec3 n = v3(0.143f, 0.374f, 1.442f), k = v3(3.983f, 2.386f, 1.603f);
    vec3 f0 = fresnel_conductor(1.0f, n, k), f90 = fresnel_conductor(0.0f, n, k);
    float e0 = 0.0f;
    float nn[3] = { n.x, n.y, n.z }, kk[3] = { k.x, k.y, k.z }, ff[3] = { f0.x, f0.y, f0.z };
    for (int c = 0; c < 3; c++) {
        float r = (ksqr(nn[c] - 1.0f) + kk[c] * kk[c]) / (ksqr(nn[c] + 1.0f) + kk[c] * kk[c]);
        e0 = fmaxf(e0, fabsf(ff[c] - r));
    }
    CHECK(e0 < 1e-5f, "condutor: F(0) = ((n-1)^2+k^2)/((n+1)^2+k^2) (erro %.2g; ouro %.3f %.3f %.3f)", e0, f0.x, f0.y, f0.z);
    CHECK(f90.x > 0.999f && f90.y > 0.999f && f90.z > 0.999f, "condutor: F(90) = 1");
    bool mono = true;
    vec3 prev = f0;
    for (int i = 1; i <= 16; i++) { // gold's red rises toward grazing after a dip: only bounded here
        vec3 f = fresnel_conductor(cosf((float)i / 16.0f * 1.5707f), n, k);
        mono = mono && f.x >= 0.0f && f.x <= 1.0f && f.z >= 0.0f && f.z <= 1.0f;
        prev = f;
    }
    (void)prev;
    CHECK(mono, "condutor: F em [0, 1] em todo ângulo");
    // the F82 fit of the conductor is close to it at every angle (the fallback without the extended module)
    vec3 B = conductor_f82_b(n, k, f0);
    float efit = 0.0f;
    for (int i = 0; i <= 16; i++) {
        float c = (float)i / 16.0f;
        vec3 a = fresnel_conductor(c, n, k), b = fresnel_f82(f0, B, c);
        efit = fmaxf(efit, fmaxf(fabsf(a.x - b.x), fmaxf(fabsf(a.y - b.y), fabsf(a.z - b.z))));
    }
    CHECK(efit < 0.05f, "condutor: o ajuste F82 a até 0,05 do Fresnel exato (%.4f)", efit);
    // toon: the sampled pdf is the evaluated one; a white diffuse toon reflects all it gets (smooth 0), less with smooth
    Lobe l = lobe_new(LOBE_TOON_DIFFUSE, v3_one(), v3(0, 0, 1));
    float sizes[3] = { 0.2f, 0.5f, 0.9f };
    bool pdf_ok = true;
    for (int si = 0; si < 3; si++)
        for (int g = 0; g < 2; g++) {
            l.type = g ? LOBE_TOON_GLOSSY : LOBE_TOON_DIFFUSE;
            l.alpha_x = sizes[si];
            l.alpha_y = 0.15f;
            vec3 wo = v3_norm(v3(0.3f, 0.1f, 0.9f));
            uint32_t seed = 1234u + (uint32_t)si;
            for (int i = 0; i < 200; i++) {
                seed = seed * 1664525u + 1013904223u;
                float u1 = (float)(seed >> 8) / 16777216.0f;
                seed = seed * 1664525u + 1013904223u;
                float u2 = (float)(seed >> 8) / 16777216.0f;
                LobeSample s = lobe_sample_local(NULL, l, wo, make_float2(u1, u2), 0.5f);
                if (!s.ok) continue;
                BsdfEval e = toon_eval_local(l, wo, s.wi);
                pdf_ok = pdf_ok && fabsf(e.pdf - s.pdf) < 1e-3f * s.pdf && fabsf(e.f.x - s.weight.x * s.pdf) < 1e-3f * e.pdf;
            }
        }
    CHECK(pdf_ok, "toon: a amostra e a avaliação têm o mesmo pdf e o peso f/pdf");
    // dispersion: n(587.6 nm) = ior and n_F - n_C = (ior - 1) / Abbe
    float nd = dispersion_ior(1.5f, 1.0f / 20.0f, 0.58756f);
    float vF = dispersion_ior(1.5f, 1.0f / 20.0f, 0.48613f), vC = dispersion_ior(1.5f, 1.0f / 20.0f, 0.65627f);
    CHECK(fabsf(nd - 1.5f) < 1e-5f && fabsf((vF - vC) - 0.5f / 20.0f) < 1e-5f,
          "dispersão: n_d = IOR e n_F - n_C = (n_d - 1) / Abbe (%.5f, %.5f)", nd, vF - vC);
    float nr = dispersion_ior(1.5f, 1.0f / 20.0f, DISPERSION_LAMBDA_R), nb = dispersion_ior(1.5f, 1.0f / 20.0f, DISPERSION_LAMBDA_B);
    CHECK(nr < 1.5f && nb > 1.5f, "dispersão: o vermelho refrata menos e o azul mais (%.4f, %.4f)", nr, nb);
}

// --- The scene of tools/cycles_motor.py ---

// The material of a case: as the script builds it, with the Layer Shader where the script uses the Principled's coat
// and sheen or a Mix Shader (what the layer stands for).
static int motor_toon(NodeTree* t, int comp, float r, float g, float b, float size, float smth) {
    int n = nadd(t, NODE_BSDF_TOON);
    t->nodes[n].prop[0] = comp;
    nset(t, n, 0, r, g, b);
    t->nodes[n].in[1][0] = size;
    t->nodes[n].in[2][0] = smth;
    return n;
}

static int motor_diffuse(NodeTree* t, float r, float g, float b) {
    int n = nadd(t, NODE_BSDF_DIFFUSE);
    nset(t, n, 0, r, g, b);
    return n;
}

// The top of a clear coat as the Layer Shader's: a Principled with a black base (only its dielectric reflection)
static int motor_clear_top(NodeTree* t, float rough, float ior) {
    int p = nadd(t, NODE_BSDF_PRINCIPLED);
    nset(t, p, 0, 0.0f, 0.0f, 0.0f);
    t->nodes[p].in[rt_sock(NODE_BSDF_PRINCIPLED, "Roughness")][0] = rough;
    t->nodes[p].in[rt_sock(NODE_BSDF_PRINCIPLED, "IOR")][0] = ior;
    return p;
}

static int motor_layer(NodeTree* t, float coverage, int top, int bottom) {
    int l = nadd(t, NODE_LAYER_SHADER);
    t->nodes[l].in[0][0] = coverage;
    nlink(t, top, 0, l, 1);
    nlink(t, bottom, 0, l, 2);
    return l;
}

static int motor_material(Scene* s, const char* name) {
    int m = mat_new(s, name);
    NodeTree* t = s->materials[m].tree;
    int o = nadd(t, NODE_OUTPUT_MATERIAL), sh = -1;
    if (strcmp(name, "toon_diffuse") == 0) {
        sh = motor_toon(t, TOON_DIFFUSE, 0.8f, 0.3f, 0.2f, 0.5f, 0.0f);
    } else if (strcmp(name, "toon_smooth") == 0) {
        sh = motor_toon(t, TOON_DIFFUSE, 0.3f, 0.6f, 0.8f, 0.3f, 0.3f);
    } else if (strcmp(name, "toon_glossy") == 0) {
        sh = nadd(t, NODE_ADD_SHADER);
        nlink(t, motor_toon(t, TOON_GLOSSY, 0.9f, 0.9f, 0.9f, 0.2f, 0.1f), 0, sh, 0);
        nlink(t, motor_toon(t, TOON_DIFFUSE, 0.2f, 0.4f, 0.8f, 0.5f, 0.05f), 0, sh, 1);
    } else if (strcmp(name, "metal_f82") == 0 || strcmp(name, "metal_phys") == 0 || strcmp(name, "metal_aniso") == 0) {
        sh = nadd(t, NODE_BSDF_METALLIC);
        Node* n = &t->nodes[sh];
        n->prop[0] = DIST_MULTI_GGX;
        if (strcmp(name, "metal_f82") == 0) {
            n->prop[1] = METAL_F82;
            nset(t, sh, 0, 0.9f, 0.6f, 0.2f);
            nset(t, sh, 1, 1.0f, 0.9f, 0.6f);
            n->in[4][0] = 0.3f;
        } else {
            n->prop[1] = METAL_PHYSICAL;
            nset(t, sh, 2, 0.143f, 0.374f, 1.442f);
            nset(t, sh, 3, 3.983f, 2.386f, 1.603f);
            n->in[4][0] = 0.2f;
            if (strcmp(name, "metal_aniso") == 0) n->in[4][0] = 0.4f, n->in[5][0] = 0.8f, n->in[6][0] = 0.1f;
        }
    } else if (strcmp(name, "refraction") == 0) {
        sh = nadd(t, NODE_BSDF_REFRACTION);
        nset(t, sh, 0, 0.9f, 0.95f, 1.0f);
        t->nodes[sh].in[1][0] = 0.05f;
        t->nodes[sh].in[2][0] = 1.45f;
    } else if (strcmp(name, "glass_film") == 0 || strcmp(name, "glass_aniso") == 0) {
        sh = nadd(t, NODE_BSDF_GLASS);
        Node* n = &t->nodes[sh];
        n->in[rt_sock(NODE_BSDF_GLASS, "IOR")][0] = 1.5f;
        if (strcmp(name, "glass_film") == 0) {
            n->in[rt_sock(NODE_BSDF_GLASS, "Roughness")][0] = 0.0f;
            n->in[rt_sock(NODE_BSDF_GLASS, "Thin Film Thickness")][0] = 400.0f;
            n->in[rt_sock(NODE_BSDF_GLASS, "Thin Film IOR")][0] = 1.33f;
        } else {
            n->in[rt_sock(NODE_BSDF_GLASS, "Roughness")][0] = 0.3f;
            n->in[rt_sock(NODE_BSDF_GLASS, "Anisotropy")][0] = 0.8f;
        }
    } else if (strcmp(name, "dispersion") == 0) {
        sh = nadd(t, NODE_BSDF_PRINCIPLED);
        Node* n = &t->nodes[sh];
        nset(t, sh, 0, 1.0f, 1.0f, 1.0f);
        n->in[rt_sock(NODE_BSDF_PRINCIPLED, "Roughness")][0] = 0.0f;
        n->in[rt_sock(NODE_BSDF_PRINCIPLED, "IOR")][0] = 1.5f;
        n->in[rt_sock(NODE_BSDF_PRINCIPLED, "Transmission Weight")][0] = 1.0f;
        n->in[rt_sock(NODE_BSDF_PRINCIPLED, "Transmission Dispersion Scale")][0] = 1.0f;
        n->in[rt_sock(NODE_BSDF_PRINCIPLED, "Transmission Dispersion Abbe Number")][0] = 20.0f;
    } else if (strcmp(name, "pbr_coat") == 0 || strcmp(name, "pbr_sheen") == 0) { // what the layers stand for
        bool coat = name[4] == 'c';
        sh = nadd(t, NODE_BSDF_PRINCIPLED);
        Node* n = &t->nodes[sh];
        if (coat) nset(t, sh, 0, 0.7f, 0.2f, 0.1f);
        else nset(t, sh, 0, 0.2f, 0.5f, 0.3f);
        n->in[rt_sock(NODE_BSDF_PRINCIPLED, "Roughness")][0] = 0.0f;
        n->in[rt_sock(NODE_BSDF_PRINCIPLED, "Specular IOR Level")][0] = 0.0f;
        if (coat) {
            n->in[rt_sock(NODE_BSDF_PRINCIPLED, "Coat Weight")][0] = 1.0f;
            n->in[rt_sock(NODE_BSDF_PRINCIPLED, "Coat Roughness")][0] = 0.1f;
            n->in[rt_sock(NODE_BSDF_PRINCIPLED, "Coat IOR")][0] = 1.5f;
        } else {
            n->in[rt_sock(NODE_BSDF_PRINCIPLED, "Sheen Weight")][0] = 1.0f;
            n->in[rt_sock(NODE_BSDF_PRINCIPLED, "Sheen Roughness")][0] = 0.5f;
        }
    } else if (strcmp(name, "dbg_diffuse") == 0) {
        sh = motor_diffuse(t, 0.8f, 0.8f, 0.8f);
    } else if (strcmp(name, "layer_coat") == 0) {
        sh = motor_layer(t, 1.0f, motor_clear_top(t, 0.1f, 1.5f), motor_diffuse(t, 0.7f, 0.2f, 0.1f));
    } else if (strcmp(name, "layer_sheen") == 0) {
        int sn = nadd(t, NODE_BSDF_SHEEN);
        nset(t, sn, 0, 1.0f, 1.0f, 1.0f);
        t->nodes[sn].in[1][0] = 0.5f;
        sh = motor_layer(t, 1.0f, sn, motor_diffuse(t, 0.2f, 0.5f, 0.3f));
    } else if (strcmp(name, "layer_cover") == 0) {
        sh = motor_layer(t, 0.5f, motor_toon(t, TOON_DIFFUSE, 0.2f, 0.3f, 0.9f, 0.4f, 0.0f), motor_diffuse(t, 0.6f, 0.6f, 0.2f));
    }
    if (sh >= 0) nlink(t, sh, 0, o, 0);
    return m;
}

static int motor_scene(Scene* s, const char* name) {
    empty_scene(s);
    s->render.world_color[0] = s->render.world_color[1] = s->render.world_color[2] = 0.05f;
    s->render.world_strength = 1.0f;
    s->render.max_bounces = s->render.diffuse_bounces = s->render.glossy_bounces = s->render.transmission_bounces = 12;
    s->render.transparent_bounces = 12;
    int sp = scene_add_primitive(s, PRIM_UV_SPHERE, v3(0, 0, 0)); // 32 x 16, radius 1, as Blender's
    mesh_set_smooth(&s->meshes[s->objects[sp].mesh], true);
    int fl = scene_add_primitive(s, PRIM_PLANE, v3(0, 0, -1));
    s->objects[fl].scale = v3(5, 5, 1);
    int fm = mat_new(s, "Floor");
    NodeTree* t = s->materials[fm].tree;
    int o = nadd(t, NODE_OUTPUT_MATERIAL), d = nadd(t, NODE_BSDF_DIFFUSE), ck = nadd(t, NODE_TEX_CHECKER), tc = nadd(t, NODE_TEX_COORD);
    nset(t, ck, 1, 0.8f, 0.8f, 0.8f);
    nset(t, ck, 2, 0.1f, 0.1f, 0.1f);
    t->nodes[ck].in[3][0] = 4.0f;
    nlink(t, tc, 3, ck, 0); // Object
    nlink(t, ck, 0, d, 0);
    nlink(t, d, 0, o, 0);
    object_set_material(&s->objects[fl], fm);
    int sun = scene_add_light_type(s, v3(0, 0, 5), LIGHT_SUN);
    s->objects[sun].rot = v3(0.0f, TL_DEG2RAD(35.0f), TL_DEG2RAD(20.0f));
    s->objects[sun].light_power_w = 3.0f;
    s->objects[sun].light_angle = TL_DEG2RAD(1.0f);
    object_set_material(&s->objects[sp], motor_material(s, name));
    scene_evaluate(s, -1);
    return sp;
}

static void motor_png(const char* name, const char* dev, const float* img, int W, int H) {
    char p[128];
    snprintf(p, sizeof p, "motor_%s_%s.png", name, dev);
    uint8_t* rgba = malloc((size_t)W * H * 4);
    render_tonemap_image(img, W, H, 0.0f, VIEW_STANDARD, rgba);
    png_write_rgba(p, rgba, W, H);
    free(rgba);
}

// Cycles' blocks of a case as an image (W x H x 3, rows from the top) for the PNGs
static void motor_ref_png(const char* name, const float* blocks, int W, int H, int B) {
    float* img = malloc(sizeof(float) * 3 * (size_t)W * H);
    int gw = W / B;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++)
            for (int c = 0; c < 3; c++) img[((size_t)y * W + x) * 3 + c] = blocks[(((H - 1 - y) / B) * gw + x / B) * 3 + c];
    motor_png(name, "cycles", img, W, H);
    free(img);
}

// Tolerances per case: the block error and the image's mean (relative), both devices
static void motor_tol(const char* name, double* tb, double* tm) {
    *tb = 0.012, *tm = 0.03;
    // Cycles 4+'s sheen is the Microfiber one (Zeltner's LTC); Tlender's the Charlie: ~9% lighter (the layer itself is
    // checked against Tlender's Principled sheen, test_motor_layer_vs_principled)
    if (strcmp(name, "layer_sheen") == 0) *tb = 0.035, *tm = 0.12;
    if (strcmp(name, "refraction") == 0 || strcmp(name, "glass_film") == 0 || strcmp(name, "dispersion") == 0)
        *tb = 0.02, *tm = 0.05; // caustics through the sphere onto the floor (noisy in both; the CPU at 256 spp)
}

static void test_motor_cycles(void) {
    printf("shading-motor: contra o Cycles 5.3 (CPU e GPU)\n");
    char path[600];
    snprintf(path, sizeof path, "%s/tests/data/shading_motor/cycles_motor.txt", TLENDER_SOURCE_DIR);
    FILE* f = fopen(path, "r");
    CHECK(f != NULL, "referência %s", path);
    if (!f) return;
    int n = 0, W = 0, H = 0, B = 0;
    if (fscanf(f, "%d %d %d %d", &n, &W, &H, &B) != 4 || n <= 0 || n > 32 || W <= 0 || B <= 0) {
        CHECK(false, "cabeçalho da referência");
        fclose(f);
        return;
    }
    const char* only = getenv("TLENDER_MOTOR_ONLY");
    bool png = getenv("TLENDER_MOTOR_PNG") != NULL;
    int nb = (W / B) * (H / B) * 3;
    float* blocks = malloc(sizeof(float) * (size_t)nb);
    for (int i = 0; i < n; i++) {
        char name[64] = "";
        if (fscanf(f, "%63s", name) != 1) break;
        for (int k = 0; k < nb; k++)
            if (fscanf(f, "%f", &blocks[k]) != 1) blocks[k] = 0.0f;
        if (only && strcmp(only, name) != 0) continue;
        static Scene s;
        motor_scene(&s, name);
        RenderCamera cam = cam_down(v3(0, 0, 6), 1.2f, W, H);
        double tb, tm;
        motor_tol(name, &tb, &tm);
        float mean[2][3] = { { 0 } };
        bool have[2] = { false, false };
        for (int dev = 0; dev < 2; dev++) {
            float* img = dev == 0 ? cpu_image(&s, &cam, 256) : gpu_image(&s, &cam, 1024, NULL);
            if (!img) continue;
            double err = 0.0, rel = 0.0;
            s1_compare(img, blocks, W, H, B, &err, &rel);
            region_mean(img, W, 0, 0, W, H, mean[dev]);
            have[dev] = true;
            printf("  %s (%s): erro médio dos blocos %.5f, média %.2f%%\n", name, dev ? "GPU" : "CPU", err, rel * 100.0);
            CHECK(err < tb && rel < tm, "%s (%s): blocos %.4f (até %.3f), média da imagem %.2f%% (até %.0f%%)", name,
                  dev ? "GPU" : "CPU", err, tb, rel * 100.0, tm * 100.0);
            if (png) motor_png(name, dev ? "gpu" : "cpu", img, W, H);
            free(img);
        }
        if (png) motor_ref_png(name, blocks, W, H, B);
        if (have[0] && have[1]) {
            double d = 0.0, m = 0.0;
            for (int k = 0; k < 3; k++) d += fabs((double)mean[0][k] - mean[1][k]), m += mean[1][k];
            double tp = tm > 0.03 ? 0.04 : 0.02; // the caustic cases: the CPU's 256 spp
            CHECK(d / fmax(m, 1e-6) < tp, "%s: CPU x GPU, média da imagem a até %.0f%% (%.2f%%)", name, tp * 100.0,
                  100.0 * d / fmax(m, 1e-6));
        }
        scene_clear(&s);
    }
    free(blocks);
    fclose(f);
}

// The Layer Shader against the Principled's own layers (the same albedo scaling): coat and sheen over a base
static void test_motor_layer_vs_principled(void) {
    printf("shading-motor: Camada de shader x camadas do Principled\n");
    const char* pairs[2][2] = { { "layer_coat", "pbr_coat" }, { "layer_sheen", "pbr_sheen" } };
    for (int k = 0; k < 2; k++) {
        float m[2] = { 0, 0 };
        for (int j = 0; j < 2; j++) {
            static Scene s;
            motor_scene(&s, pairs[k][j]);
            RenderCamera cam = cam_down(v3(0, 0, 6), 1.2f, 32, 32);
            float* img = g_gpu_ok ? gpu_image(&s, &cam, 1024, NULL) : cpu_image(&s, &cam, 256);
            m[j] = img ? image_mean(img, 32, 32) : -1.0f;
            free(img);
            scene_clear(&s);
        }
        printf("  %s %.4f, %s %.4f\n", pairs[k][0], m[0], pairs[k][1], m[1]);
        CHECK(fabsf(m[0] - m[1]) < 0.01f * m[1], "%s igual ao Principled (%.4f x %.4f)", pairs[k][0], m[0], m[1]);
    }
}

// --- Energy: white furnaces, the layer against adding, the anisotropic glass ---

static float motor_furnace(const char* name, bool gpu, int top_kind) {
    static Scene s;
    empty_scene(&s);
    s.render.world_color[0] = s.render.world_color[1] = s.render.world_color[2] = 1.0f;
    s.render.world_strength = 1.0f;
    s.render.max_bounces = s.render.diffuse_bounces = s.render.glossy_bounces = 32;
    int sp = scene_add_primitive(&s, PRIM_UV_SPHERE, v3(0, 0, 0));
    mesh_set_smooth(&s.meshes[s.objects[sp].mesh], true);
    int m = mat_new(&s, name);
    NodeTree* t = s.materials[m].tree;
    int o = nadd(t, NODE_OUTPUT_MATERIAL), sh;
    if (top_kind == 0) { // toon diffuse, white
        sh = motor_toon(t, TOON_DIFFUSE, 1.0f, 1.0f, 1.0f, 0.6f, 0.0f);
    } else if (top_kind == 1 || top_kind == 2) { // a rough clear coat over white: layered or simply added
        int top = motor_clear_top(t, 0.4f, 1.5f), bot = motor_diffuse(t, 1.0f, 1.0f, 1.0f);
        if (top_kind == 1) {
            sh = motor_layer(t, 1.0f, top, bot);
        } else {
            sh = nadd(t, NODE_ADD_SHADER);
            nlink(t, top, 0, sh, 0);
            nlink(t, bot, 0, sh, 1);
        }
    } else { // sheen and coat stacked over white: two layers
        int sn = nadd(t, NODE_BSDF_SHEEN);
        nset(t, sn, 0, 1.0f, 1.0f, 1.0f);
        int inner = motor_layer(t, 1.0f, motor_clear_top(t, 0.2f, 1.5f), motor_diffuse(t, 1.0f, 1.0f, 1.0f));
        sh = motor_layer(t, 1.0f, sn, inner);
    }
    nlink(t, sh, 0, o, 0);
    object_set_material(&s.objects[sp], m);
    scene_evaluate(&s, -1);
    RenderCamera cam = cam_down(v3(0, 0, 6), 0.5f, 16, 16); // inside the sphere's disk
    float* img = gpu ? gpu_image(&s, &cam, 512, NULL) : cpu_image(&s, &cam, 256);
    float v = img ? image_mean(img, 16, 16) : -1.0f;
    free(img);
    scene_clear(&s);
    return v;
}

static void test_motor_energy(void) {
    printf("shading-motor: fornos brancos\n");
    for (int dev = 0; dev < (g_gpu_ok ? 2 : 1); dev++) {
        const char* d = dev ? "GPU" : "CPU";
        float toon = motor_furnace("toon", dev, 0), layer = motor_furnace("layer", dev, 1), add = motor_furnace("add", dev, 2);
        float two = motor_furnace("two", dev, 3);
        printf("  %s: toon %.4f, camada %.4f, somar %.4f, duas camadas %.4f\n", d, toon, layer, add, two);
        CHECK(fabsf(toon - 1.0f) < 0.01f, "forno branco do Toon difuso (%s): %.4f (1)", d, toon);
        CHECK(layer > 0.97f && layer < 1.01f, "forno branco da camada: verniz sobre branco (%s) %.4f, sem ganhar energia", d, layer);
        CHECK(add > layer + 0.03f, "somar o verniz ganha energia (%s: %.4f) e a camada não (%.4f)", d, add, layer);
        CHECK(two > 0.95f && two < 1.01f, "forno branco de duas camadas (aveludado sobre verniz sobre branco, %s): %.4f", d, two);
    }
}

static void test_motor_glass_aniso(void) {
    printf("shading-motor: vidro anisotrópico e metal anisotrópico (CPU x GPU)\n");
    const char* cases[2] = { "glass_aniso", "metal_aniso" };
    for (int c = 0; c < 2; c++) {
        static Scene s;
        motor_scene(&s, cases[c]);
        RenderCamera cam = cam_down(v3(0, 0, 6), 1.2f, 64, 64);
        float* a = cpu_image(&s, &cam, 128);
        float* b = gpu_image(&s, &cam, 512, NULL);
        // the same without the anisotropy
        NodeTree* t = s.materials[s.objects[0].mat_slots[0] >= 0 ? s.objects[0].mat_slots[0] : 0].tree;
        for (int i = 0; t && i < t->node_count; i++) {
            if (t->nodes[i].type == NODE_BSDF_GLASS) t->nodes[i].in[rt_sock(NODE_BSDF_GLASS, "Anisotropy")][0] = 0.0f;
            if (t->nodes[i].type == NODE_BSDF_METALLIC) t->nodes[i].in[5][0] = 0.0f;
        }
        scene_evaluate(&s, -1);
        float* iso = cpu_image(&s, &cam, 128);
        if (a && b && iso) {
            double d = 0.0, m = 0.0, diff = 0.0;
            for (int k = 0; k < 64 * 64 * 3; k++) {
                d += fabs((double)a[k] - b[k]);
                m += b[k];
                diff += fabs((double)a[k] - iso[k]);
            }
            float ma = image_mean(a, 64, 64), mb = image_mean(b, 64, 64);
            printf("  %s: CPU %.4f, GPU %.4f, diferença por pixel %.4f; sem anisotropia muda %.4f\n", cases[c], ma, mb,
                   d / (64.0 * 64 * 3), diff / (64.0 * 64 * 3));
            CHECK(fabsf(ma - mb) < 0.02f * mb, "%s: CPU x GPU, média a até 2%%", cases[c]);
            CHECK(diff / (64.0 * 64 * 3) > 0.003, "%s: a anisotropia muda a imagem", cases[c]);
        }
        free(a);
        free(b);
        free(iso);
        scene_clear(&s);
    }
}

// --- The Real-Time engine: the same closures, its lighting against the path tracer ---

static void test_motor_realtime(void) {
    printf("shading-motor: Tempo real contra o path tracer\n");
    const char* cases[] = { "toon_diffuse", "toon_glossy", "metal_phys", "layer_coat", "layer_sheen", "layer_cover" };
    for (int c = 0; c < (int)(sizeof cases / sizeof cases[0]); c++) {
        static Scene s;
        motor_scene(&s, cases[c]);
        add_camera(&s, v3(0, -5.5f, 2.2f), v3(TL_DEG2RAD(68.0f), 0, 0), 50.0f);
        s.render.res_x = 96, s.render.res_y = 96, s.render.res_percent = 100;
        s.render.view_transform = VIEW_STANDARD;
        s.render.engine = RENDER_ENGINE_REALTIME;
        s.render.rt.bloom = 0;
        s.render.rt.final_frames = 64;
        scene_evaluate(&s, -1);
        char name[64];
        snprintf(name, sizeof name, "motor_%s", cases[c]);
        // rough metal: the engine's traced reflections are filtered (darker by ~10% on this sphere: the note)
        bool metal = strncmp(cases[c], "metal", 5) == 0;
        test_rt_vs_path_tracer(name, &s, 1024, metal ? 0.15 : 0.08, 0.15);
        scene_clear(&s);
    }
}

// --- The extended module's flag, the .tlend and the .blend ---

static int motor_flags(Scene* s) {
    char err[256] = "";
    RenderScene rs;
    if (!render_scene_build(s, &rs, err, sizeof err)) return -1;
    int flags = s1_kd_int(rs.kfloats + KD_OFFSET, KD_FLAGS);
    render_scene_free(&rs);
    return flags;
}

static int motor_find(const NodeTree* t, int type) {
    for (int i = 0; t && i < t->node_count; i++)
        if (t->nodes[i].type == type) return i;
    return -1;
}

static void motor_check_tree(const NodeTree* t, const char* what) {
    int p = motor_find(t, NODE_BSDF_PRINCIPLED), to = motor_find(t, NODE_BSDF_TOON), me = motor_find(t, NODE_BSDF_METALLIC);
    int re = motor_find(t, NODE_BSDF_REFRACTION), gl = motor_find(t, NODE_BSDF_GLASS);
    CHECK(p >= 0 && to >= 0 && me >= 0 && re >= 0 && gl >= 0, "%s: os cinco nodes", what);
    if (p < 0 || to < 0 || me < 0 || re < 0 || gl < 0) return;
    const Node* P = &t->nodes[p];
    CHECK(fabsf(P->in[rt_sock(NODE_BSDF_PRINCIPLED, "Transmission Dispersion Scale")][0] - 0.75f) < 1e-5f &&
              fabsf(P->in[rt_sock(NODE_BSDF_PRINCIPLED, "Transmission Dispersion Abbe Number")][0] - 35.0f) < 1e-4f,
          "%s: a dispersão do Principled (0,75, Abbe 35)", what);
    CHECK(t->nodes[to].prop[0] == TOON_GLOSSY && fabsf(t->nodes[to].in[1][0] - 0.25f) < 1e-5f &&
              fabsf(t->nodes[to].in[2][0] - 0.125f) < 1e-5f, "%s: Toon brilhante 0,25 / 0,125", what);
    const Node* M = &t->nodes[me];
    CHECK(M->prop[0] == DIST_GGX && M->prop[1] == METAL_PHYSICAL && fabsf(M->in[2][2] - 1.442f) < 1e-4f &&
              fabsf(M->in[3][0] - 3.983f) < 1e-4f && fabsf(M->in[4][0] - 0.2f) < 1e-5f,
          "%s: Metálico condutor físico GGX, IOR e extinção do ouro", what);
    CHECK(fabsf(t->nodes[re].in[2][0] - 1.33f) < 1e-5f, "%s: Refração IOR 1,33", what);
    CHECK(fabsf(t->nodes[gl].in[rt_sock(NODE_BSDF_GLASS, "Anisotropy")][0] - 0.5f) < 1e-5f &&
              fabsf(t->nodes[gl].in[rt_sock(NODE_BSDF_GLASS, "Thin Film Thickness")][0] - 300.0f) < 1e-3f,
          "%s: Vidro com anisotropia 0,5 e película de 300 nm", what);
}

static const NodeTree* motor_material_tree(const Scene* s, const char* name) {
    for (int i = 0; i < s->material_count; i++)
        if (strcmp(s->materials[i].name, name) == 0) return s->materials[i].tree;
    return NULL;
}

static void test_motor_files(void) {
    printf("shading-motor: módulo estendido, .tlend e .blend\n");
    static Scene s;
    motor_scene(&s, "metal_f82");
    scene_add_camera(&s, v3(0, -6, 0), v3(1.5707963f, 0.0f, 0.0f));
    int f0 = motor_flags(&s);
    CHECK(f0 >= 0 && (f0 & KD_FLAG_HAIR) == 0, "Metálico F82: sem o módulo estendido");
    scene_clear(&s);
    const char* ext[] = { "toon_diffuse", "metal_phys", "refraction", "dispersion" };
    for (int i = 0; i < 4; i++) {
        motor_scene(&s, ext[i]);
        scene_add_camera(&s, v3(0, -6, 0), v3(1.5707963f, 0.0f, 0.0f));
        int f = motor_flags(&s);
        CHECK(f >= 0 && (f & KD_FLAG_HAIR) != 0, "%s: o módulo estendido (KD_FLAG_HAIR)", ext[i]);
        scene_clear(&s);
    }
    motor_scene(&s, "layer_coat");
    scene_add_camera(&s, v3(0, -6, 0), v3(1.5707963f, 0.0f, 0.0f));
    int fl = motor_flags(&s);
    CHECK(fl >= 0 && (fl & KD_FLAG_HAIR) == 0, "Camada de shader: sem o módulo estendido");
    scene_clear(&s);
    // the .blend of Blender 5.3 (tools/motor_blend.py), the .tlend and back, and the export to 5.3
    char bpath[600], err[256] = "";
    snprintf(bpath, sizeof bpath, "%s/tests/data/shading_motor/motor_v503.blend", TLENDER_SOURCE_DIR);
    scene_init_empty(&s);
    BlendImport imp;
    BlendImportOptions opt;
    blend_import_options_default(&opt);
    bool ok = blend_import_file(&s, bpath, &opt, &imp, err, sizeof err);
    CHECK(ok, ".blend 5.3: importar: %s", err);
    if (!ok) return;
    motor_check_tree(motor_material_tree(&s, "Motor"), ".blend 5.3");
    blend_import_free(&imp);
    View3D v;
    view3d_init(&v);
    const char* tp = "tlender_test_motor.tlend";
    static Scene b;
    CHECK(scene_save_file(&s, &v, tp, err, sizeof err), "salvar .tlend: %s", err);
    CHECK(scene_load_file(&b, NULL, tp, err, sizeof err), "abrir .tlend: %s", err);
    motor_check_tree(motor_material_tree(&b, "Motor"), ".tlend");
    scene_clear(&b);
    remove(tp);
    BlendExportOptions eo;
    blend_export_options_default(&eo);
    eo.target_version = 503;
    BlendExportReport rep;
    const char* xp = "tlender_test_motor_503.blend";
    bool ex = blend_export_file(&s, xp, &eo, &rep, err, sizeof err);
    CHECK(ex, "exportar para o Blender 5.3: %s", err);
    static Scene r;
    scene_init_empty(&r);
    BlendImport ri;
    bool rd = ex && blend_import_file(&r, xp, &opt, &ri, err, sizeof err);
    CHECK(rd, "ler de volta o exportado: %s", err);
    if (rd) {
        motor_check_tree(motor_material_tree(&r, "Motor"), "Blender 5.3 e de volta");
        blend_import_free(&ri);
    }
    scene_clear(&r);
    remove(xp);
    // the Layer Shader in the .tlend (Tlender's own node)
    scene_clear(&s);
    motor_scene(&s, "layer_cover");
    CHECK(scene_save_file(&s, &v, tp, err, sizeof err), "salvar a camada: %s", err);
    CHECK(scene_load_file(&b, NULL, tp, err, sizeof err), "abrir a camada: %s", err);
    const NodeTree* lt = motor_material_tree(&b, "layer_cover");
    int li = motor_find(lt, NODE_LAYER_SHADER);
    CHECK(li >= 0 && fabsf(lt->nodes[li].in[0][0] - 0.5f) < 1e-6f && nodetree_input_link(lt, li, 1) >= 0 &&
              nodetree_input_link(lt, li, 2) >= 0, ".tlend: a Camada de shader com a cobertura e as duas ligações");
    scene_clear(&b);
    scene_clear(&s);
    remove(tp);
}

static void motor_debug_dump(void) {
    static Scene s;
    motor_scene(&s, getenv("TLENDER_MOTOR_DUMP"));
    for (int m = 0; m < s.material_count; m++) {
        SvmCompiled c;
        svm_compile_material(s.materials[m].tree, &c, false);
        int flags;
        memcpy(&flags, &c.kmat[KMAT_FLAGS], sizeof flags);
        printf("material %d '%s': ok %d, entrada %d, flags 0x%x, grupos 0x%x, %d palavras:", m, s.materials[m].name, c.ok,
               c.surface_entry, flags, c.node_groups, c.code_len);
        for (int i = 0; i < c.code_len; i++) printf(" %d", c.code[i]);
        printf("\n");
        svm_compiled_free(&c);
    }
    RenderCamera cam = cam_down(v3(0, 0, 6), 1.2f, 16, 16);
    float* img = cpu_image(&s, &cam, 64);
    if (img) printf("centro: %.4f %.4f %.4f, canto: %.4f %.4f %.4f\n", img[(8 * 16 + 8) * 3], img[(8 * 16 + 8) * 3 + 1],
                    img[(8 * 16 + 8) * 3 + 2], img[0], img[1], img[2]);
    free(img);
    scene_clear(&s);
}

static void test_shading_motor_all(void) {
    if (getenv("TLENDER_MOTOR_DUMP")) {
        motor_debug_dump();
        return;
    }
    test_motor_kernel();
    test_motor_files();
    test_motor_energy();
    test_motor_layer_vs_principled();
    test_motor_cycles();
    if (g_gpu_ok) {
        test_motor_glass_aniso();
        test_motor_realtime();
    }
}

static int test_shading_motor_main(void) {
    char err[256] = "";
    g_gpu_ok = test_gpu_device(err, sizeof err);
    if (!g_gpu_ok) printf("  (sem GPU: %s)\n", err);
    test_shading_motor_all();
    if (g_gpu_ok) {
        gpu_device_destroy(&g_gpu);
        g_gpu_ok = false;
    }
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
