// Wave 0.08, session S1 (shading): subsurface scattering by random walk (Principled BSDF and the Subsurface Scattering
// node), the Noise Texture in 1D to 4D with its five types, and the fire / smoke volume nodes. Against Cycles 5.1
// (tests/data/shading_s1/cycles_s1.txt from tools/cycles_s1.py), CPU and GPU; the .tlend v75 and the .blend (Blender 4.0
// and 5.1 files from tools/s1_blend.py, exported to every target and read back). Included by test_core.c after
// test_shading.c (its helpers). `tlender_tests shading-s1`.
#include "kernel/kernel_svm_tex.h"

// --- The Noise Texture's kernel ---

static void test_s1_noise_kernel(void) {
    printf("shading-s1: Noise 1D a 4D no kernel\n");
    uint32_t seed = 987654u;
    bool finite = true, det = true, same3 = true, range = true;
    float worst3 = 0.0f;
    for (int i = 0; i < 4000; i++) {
        float r[4];
        for (int k = 0; k < 4; k++) {
            seed = seed * 1664525u + 1013904223u;
            r[k] = ((float)(seed >> 8) / 16777216.0f) * 8.0f - 4.0f;
        }
        vec3 p = v3(r[0], r[1], r[2]);
        float detail = (float)(i % 7) * 0.75f;
        for (int dims = 1; dims <= 4; dims++)
            for (int type = 0; type <= NOISE_HETERO_TERRAIN; type++) {
                TexResult a = tex_noise(dims, type, true, p, r[3], 2.0f, detail, 0.5f, 2.0f, 0.5f, 1.0f, 0.3f, true);
                TexResult b = tex_noise(dims, type, true, p, r[3], 2.0f, detail, 0.5f, 2.0f, 0.5f, 1.0f, 0.3f, true);
                finite = finite && isfinite(a.fac) && isfinite(a.color.y) && isfinite(a.color.z);
                det = det && a.fac == b.fac && a.color.y == b.color.y;
                if (type == NOISE_FBM) range = range && a.fac > -0.05f && a.fac < 1.05f;
            }
        // 3D fBM is the Noise of before (the Wave and the simulation textures still call noise_fbm)
        TexResult n3 = tex_noise(3, NOISE_FBM, true, p, 0.0f, 1.0f, detail, 0.5f, 2.0f, 0.0f, 1.0f, 0.0f, false);
        float old = noise_fbm(p, detail, 0.5f, 2.0f, true);
        worst3 = fmaxf(worst3, fabsf(n3.fac - old));
        same3 = same3 && fabsf(n3.fac - old) < 1e-5f;
    }
    CHECK(finite, "todas as saídas finitas (4 dimensões x 5 tipos)");
    CHECK(det, "mesmo ponto, mesmo valor");
    CHECK(range, "fBM normalizado em [0, 1]");
    CHECK(same3, "3D fBM igual ao Noise de antes (diferença %.2g)", worst3);
    // 4D: W changes the value; 1D only reads W
    TexResult a = tex_noise(4, NOISE_FBM, true, v3(0.3f, 0.7f, 0.1f), 0.0f, 3.0f, 2.0f, 0.5f, 2.0f, 0.0f, 1.0f, 0.0f, false);
    TexResult b = tex_noise(4, NOISE_FBM, true, v3(0.3f, 0.7f, 0.1f), 0.4f, 3.0f, 2.0f, 0.5f, 2.0f, 0.0f, 1.0f, 0.0f, false);
    TexResult c = tex_noise(1, NOISE_FBM, true, v3(0.3f, 0.7f, 0.1f), 0.4f, 3.0f, 2.0f, 0.5f, 2.0f, 0.0f, 1.0f, 0.0f, false);
    TexResult d = tex_noise(1, NOISE_FBM, true, v3(5.0f, -2.0f, 9.0f), 0.4f, 3.0f, 2.0f, 0.5f, 2.0f, 0.0f, 1.0f, 0.0f, false);
    CHECK(a.fac != b.fac, "4D: W anima o ruído (%.4f -> %.4f)", a.fac, b.fac);
    CHECK(c.fac == d.fac, "1D: só W conta (o vetor é ignorado)");
}

// --- Against Cycles: subsurface scattering and the Noise Texture ---

typedef struct S1Ref {
    char name[64];
    float* blocks; // mean RGB per block, rows from the bottom
} S1Ref;

static int s1_read_refs(S1Ref* refs, int cap, int* W, int* H, int* B) {
    char path[600];
    snprintf(path, sizeof path, "%s/tests/data/shading_s1/cycles_s1.txt", TLENDER_SOURCE_DIR);
    FILE* f = fopen(path, "r");
    CHECK(f != NULL, "referência %s", path);
    if (!f) return 0;
    int n = 0;
    if (fscanf(f, "%d %d %d %d", &n, W, H, B) != 4 || n <= 0 || n > cap || *W <= 0 || *B <= 0) {
        CHECK(false, "cabeçalho da referência");
        fclose(f);
        return 0;
    }
    int nb = (*W / *B) * (*H / *B) * 3;
    for (int i = 0; i < n; i++) {
        refs[i].blocks = malloc(sizeof(float) * (size_t)nb);
        if (fscanf(f, "%63s", refs[i].name) != 1) refs[i].name[0] = 0;
        for (int k = 0; k < nb; k++)
            if (fscanf(f, "%f", &refs[i].blocks[k]) != 1) refs[i].blocks[k] = 0.0f;
    }
    fclose(f);
    return n;
}

// Mean absolute error of the image's blocks against the reference, and the error of the image's mean (relative)
static void s1_compare(const float* img, const float* ref, int W, int H, int B, double* err, double* rel_mean) {
    int gw = W / B, gh = H / B;
    double e = 0.0, si = 0.0, sr = 0.0;
    for (int by = 0; by < gh; by++)
        for (int bx = 0; bx < gw; bx++) {
            float mean[3];
            region_mean(img, W, bx * B, H - (by + 1) * B, (bx + 1) * B, H - by * B, mean);
            for (int k = 0; k < 3; k++) {
                float r = ref[(by * gw + bx) * 3 + k];
                e += fabs((double)mean[k] - r);
                si += mean[k];
                sr += r;
            }
        }
    *err = e / (double)(gw * gh * 3);
    *rel_mean = sr > 0.0 ? fabs(si - sr) / sr : fabs(si);
}

// The SSS scene of tools/cycles_s1.py: smooth UV sphere, a sun (front or behind), a dim gray world
static int s1_sss_scene(Scene* s, const char* name) {
    empty_scene(s);
    s->render.world_color[0] = s->render.world_color[1] = s->render.world_color[2] = 0.05f;
    s->render.world_strength = 1.0f;
    s->render.max_bounces = 12;
    int sp = scene_add_primitive(s, PRIM_UV_SPHERE, v3(0, 0, 0)); // 32 x 16, radius 1, as Blender's
    mesh_set_smooth(&s->meshes[s->objects[sp].mesh], true);
    bool back = strcmp(name, "sss_back") == 0;
    int sun = scene_add_light_type(s, v3(0, 0, 5), LIGHT_SUN);
    s->objects[sun].rot = v3(0.0f, TL_DEG2RAD(back ? 160.0f : 35.0f), TL_DEG2RAD(20.0f));
    s->objects[sun].light_power_w = 3.0f;
    s->objects[sun].light_angle = TL_DEG2RAD(1.0f);
    int m = mat_new(s, name);
    NodeTree* t = s->materials[m].tree;
    int o = nadd(t, NODE_OUTPUT_MATERIAL);
    if (strcmp(name, "sss_node") == 0) {
        int n = nadd(t, NODE_SUBSURFACE_SCATTERING);
        t->nodes[n].prop[0] = SSS_RANDOM_WALK;
        nset(t, n, 0, 0.4f, 0.8f, 0.3f);
        t->nodes[n].in[1][0] = 0.3f;
        nset(t, n, 2, 1.0f, 0.6f, 0.3f);
        t->nodes[n].in[3][0] = 1.33f;
        t->nodes[n].in[4][0] = 1.0f;
        nlink(t, n, 0, o, 0);
    } else {
        int b = nadd(t, NODE_BSDF_PRINCIPLED);
        Node* p = &t->nodes[b];
        p->in[7][0] = 1.0f; // weight
        p->in[2][0] = 0.5f; // roughness
        if (strcmp(name, "sss_rw") == 0 || strcmp(name, "sss_skin") == 0) {
            nset(t, b, 0, 0.8f, 0.35f, 0.25f);
            nset(t, b, 8, 1.0f, 0.2f, 0.1f);
            p->in[9][0] = 0.25f;
            p->prop[1] = strcmp(name, "sss_skin") == 0 ? SSS_RANDOM_WALK_SKIN : SSS_RANDOM_WALK;
        } else if (strcmp(name, "sss_half") == 0) {
            nset(t, b, 0, 0.3f, 0.6f, 0.8f);
            nset(t, b, 8, 0.5f, 0.5f, 1.0f);
            p->in[9][0] = 0.4f, p->in[7][0] = 0.5f, p->in[2][0] = 0.2f;
        } else if (strcmp(name, "sss_aniso") == 0) {
            nset(t, b, 0, 0.7f, 0.7f, 0.5f);
            nset(t, b, 8, 1.0f, 1.0f, 1.0f);
            p->in[9][0] = 0.3f, p->in[11][0] = 0.8f;
        } else { // back
            nset(t, b, 0, 0.9f, 0.5f, 0.3f);
            nset(t, b, 8, 1.0f, 0.4f, 0.2f);
            p->in[9][0] = 1.0f;
        }
        nlink(t, b, 0, o, 0);
    }
    object_set_material(&s->objects[sp], m);
    scene_evaluate(s, -1);
    return sp;
}

static const char* const S1_NOISE_DIMS[] = { "1d", "2d", "3d", "4d" };

// The Noise scene: the 2 m plane, the texture's Color through an Emission (Object coordinates; 1D: W = X)
static void s1_noise_scene(Scene* s, const char* name) {
    empty_scene(s);
    int pl = scene_add_primitive(s, PRIM_PLANE, v3(0, 0, 0));
    int m = mat_new(s, name);
    NodeTree* t = s->materials[m].tree;
    int tc = nadd(t, NODE_TEX_COORD), nz = nadd(t, NODE_TEX_NOISE), e = nadd(t, NODE_EMISSION), o = nadd(t, NODE_OUTPUT_MATERIAL);
    Node* n = &t->nodes[nz];
    int dims = 3, type = NOISE_FBM;
    for (int k = 0; k < 4; k++)
        if (strstr(name, S1_NOISE_DIMS[k])) dims = k + 1;
    if (strstr(name, "multi")) type = NOISE_MULTIFRACTAL, dims = 3;
    if (strstr(name, "ridged")) type = NOISE_RIDGED_MULTIFRACTAL, dims = 4;
    if (strstr(name, "hybrid")) type = NOISE_HYBRID_MULTIFRACTAL, dims = 2;
    if (strstr(name, "hetero")) type = NOISE_HETERO_TERRAIN, dims = 3;
    n->prop[0] = dims - 1, n->prop[1] = type, n->prop[2] = strstr(name, "raw") ? 0 : 1;
    // inputs: 0 Vector, 1 W, 2 Scale, 3 Detail, 4 Roughness, 5 Lacunarity, 6 Offset, 7 Gain, 8 Distortion
    float* in[9];
    for (int k = 0; k < 9; k++) in[k] = n->in[k];
    if (strcmp(name, "noise_3d_fbm") == 0) in[2][0] = 3.0f, in[3][0] = 2.5f, in[4][0] = 0.6f;
    if (strcmp(name, "noise_1d") == 0) in[2][0] = 4.0f, in[3][0] = 3.0f;
    if (strcmp(name, "noise_2d") == 0) in[2][0] = 3.0f, in[3][0] = 1.5f, in[8][0] = 0.7f;
    if (strcmp(name, "noise_4d") == 0) in[1][0] = 1.3f, in[2][0] = 2.5f, in[3][0] = 2.0f, in[8][0] = 0.3f;
    if (strcmp(name, "noise_4d_raw") == 0) in[1][0] = -0.7f, in[2][0] = 2.0f, in[3][0] = 4.0f, in[5][0] = 2.5f;
    if (strcmp(name, "noise_multi") == 0) in[2][0] = 2.0f, in[3][0] = 3.5f, in[4][0] = 0.4f;
    if (strcmp(name, "noise_ridged") == 0) in[1][0] = 0.4f, in[2][0] = 2.0f, in[3][0] = 3.0f, in[6][0] = 1.0f, in[7][0] = 2.0f;
    if (strcmp(name, "noise_hybrid") == 0) in[2][0] = 2.0f, in[3][0] = 2.7f, in[6][0] = 0.6f, in[7][0] = 1.2f, in[4][0] = 0.45f;
    if (strcmp(name, "noise_hetero") == 0) in[2][0] = 2.0f, in[3][0] = 2.2f, in[6][0] = 0.3f, in[4][0] = 0.5f;
    if (dims == 1) {
        int sx = nadd(t, NODE_SEPARATE_XYZ);
        nlink(t, tc, 3, sx, 0);
        nlink(t, sx, 0, nz, 1);
    } else {
        nlink(t, tc, 3, nz, 0);
    }
    if (type == NOISE_FBM && n->prop[2]) {
        nlink(t, nz, 1, e, 0);
    } else { // as tools/cycles_s1.py: raw values go below 0 (Cycles keeps a negative emission): x 0.25 + 0.5
        int ma = nadd(t, NODE_VECTOR_MATH);
        t->nodes[ma].prop[0] = VMATH_MULTIPLY_ADD;
        nset(t, ma, 1, 0.25f, 0.25f, 0.25f);
        nset(t, ma, 2, 0.5f, 0.5f, 0.5f);
        nlink(t, nz, 1, ma, 0);
        nlink(t, ma, 0, e, 0);
    }
    nlink(t, e, 0, o, 0);
    object_set_material(&s->objects[pl], m);
    scene_evaluate(s, -1);
}

static void test_s1_cycles(void) {
    printf("shading-s1: subsuperfície e Noise contra o Cycles 5.1\n");
    S1Ref refs[32];
    int W = 0, H = 0, B = 0;
    int n = s1_read_refs(refs, 32, &W, &H, &B);
    bool png = getenv("TLENDER_S1_PNG") != NULL;
    for (int i = 0; i < n; i++) {
        static Scene s;
        bool sss = strncmp(refs[i].name, "sss", 3) == 0;
        if (sss) s1_sss_scene(&s, refs[i].name);
        else s1_noise_scene(&s, refs[i].name);
        RenderCamera cam = sss ? cam_down(v3(0, 0, 6), 1.2f, W, H) : cam_down(v3(0, 0, 3), 1.0f, W, H);
        for (int dev = 0; dev < 2; dev++) {
            int spp = sss ? (dev ? 1024 : 256) : 16; // the CPU with fewer samples: 64 px per block keep the mean
            float* img = dev == 0 ? cpu_image(&s, &cam, spp) : gpu_image(&s, &cam, spp, NULL);
            if (!img) continue;
            double err = 0.0, rel = 0.0;
            s1_compare(img, refs[i].blocks, W, H, B, &err, &rel);
            printf("  %s (%s): erro médio dos blocos %.5f, média %.2f%%\n", refs[i].name, dev ? "GPU" : "CPU", err, rel * 100.0);
            if (sss) // noisy: the blocks within 0.02 on average and the image's mean within 4%
                CHECK(err < 0.02 && rel < 0.04, "%s (%s): erro médio dos blocos %.4f, média da imagem %.2f%%", refs[i].name,
                      dev ? "GPU" : "CPU", err, rel * 100.0);
            else
                CHECK(err < 0.004, "%s (%s): erro médio dos blocos %.5f", refs[i].name, dev ? "GPU" : "CPU", err);
            if (png) {
                char p[128];
                snprintf(p, sizeof p, "s1_%s_%s.png", refs[i].name, dev ? "gpu" : "cpu");
                uint8_t* rgba = malloc((size_t)W * H * 4);
                for (int k = 0; k < W * H; k++) {
                    for (int c = 0; c < 3; c++) {
                        float v = img[k * 3 + c];
                        v = v <= 0.0031308f ? v * 12.92f : 1.055f * powf(fmaxf(v, 0.0f), 1.0f / 2.4f) - 0.055f;
                        rgba[k * 4 + c] = (uint8_t)(fminf(fmaxf(v, 0.0f), 1.0f) * 255.0f + 0.5f);
                    }
                    rgba[k * 4 + 3] = 255;
                }
                png_write_rgba(p, rgba, W, H);
                free(rgba);
            }
            free(img);
        }
        scene_clear(&s);
        free(refs[i].blocks);
    }
}

// --- Subsurface: energy, the diffuse fallback, the lobe and the flags ---

static int s1_kd_int(const float* kd, int i) {
    int v;
    memcpy(&v, &kd[i], sizeof v);
    return v;
}

static void test_s1_sss_basics(void) {
    printf("shading-s1: subsuperfície (lobo, sinalizadores, sem raio = difuso)\n");
    static Scene s;
    s1_sss_scene(&s, "sss_rw");
    char err[256] = "";
    scene_add_camera(&s, v3(0, -6, 0), v3(1.5707963f, 0.0f, 0.0f)); // render_scene_build needs one
    RenderScene rs;
    bool ok = render_scene_build(&s, &rs, err, sizeof err);
    CHECK(ok, "cena montada: %s", err);
    int flags = ok ? s1_kd_int(rs.kfloats + KD_OFFSET, KD_FLAGS) : 0;
    CHECK((flags & KD_FLAG_SSS) != 0, "KD_FLAG_SSS ligado com Subsurface Weight 1 (a variante da GPU com o random walk)");
    if (ok) render_scene_free(&rs);
    // weight 0: no flag (the plain variant)
    for (int i = 0; i < s.materials[0].tree->node_count; i++)
        if (s.materials[0].tree->nodes[i].type == NODE_BSDF_PRINCIPLED) s.materials[0].tree->nodes[i].in[7][0] = 0.0f;
    ok = render_scene_build(&s, &rs, err, sizeof err);
    flags = ok ? s1_kd_int(rs.kfloats + KD_OFFSET, KD_FLAGS) : 0;
    CHECK(ok && (flags & KD_FLAG_SSS) == 0, "sem subsuperfície, sem KD_FLAG_SSS");
    if (ok) render_scene_free(&rs);
    scene_clear(&s);
    // A furnace: white SSS sphere in a white world, no lights: no energy gained, and little lost (the walk stops after
    // 256 bounces, as Cycles'; long walks in a white medium are lost)
    s1_sss_scene(&s, "sss_rw");
    for (int i = s.object_count - 1; i >= 0; i--)
        if (s.objects[i].type == OBJ_LIGHT) s.objects[i].visible = false, s.objects[i].hide = true;
    s.render.world_color[0] = s.render.world_color[1] = s.render.world_color[2] = 1.0f;
    s.render.max_bounces = 64;
    s.render.diffuse_bounces = 64;
    for (int i = 0; i < s.materials[0].tree->node_count; i++) {
        Node* p = &s.materials[0].tree->nodes[i];
        if (p->type != NODE_BSDF_PRINCIPLED) continue;
        p->in[0][0] = p->in[0][1] = p->in[0][2] = 1.0f;
        p->in[3][0] = 1.0f; // IOR 1: no specular layer
    }
    scene_evaluate(&s, -1);
    RenderCamera c2 = cam_down(v3(0, 0, 6), 0.5f, 16, 16); // inside the sphere's disk
    float* a = cpu_image(&s, &c2, 256);
    float* b = gpu_image(&s, &c2, 256, NULL);
    float ma = a ? image_mean(a, 16, 16) : -1.0f, mb = b ? image_mean(b, 16, 16) : -1.0f;
    printf("  forno branco: CPU %.4f, GPU %.4f\n", ma, mb);
    if (a) CHECK(ma > 0.85f && ma < 1.02f, "forno branco (CPU): %.4f", ma);
    if (b) CHECK(mb > 0.85f && mb < 1.02f && (!a || fabsf(ma - mb) < 0.02f), "forno branco (GPU): %.4f", mb);
    free(a);
    free(b);
    scene_clear(&s);
}

// --- Fire: colors and the smoke inputs ---

// The simulated fire of test_smoke.c, frame 14, seen from the side; `edit` sets the Fire node's inputs. The mean color
// of the flame pixels (out[0..2]) and of the image (out[3]).
static void s1_fire_render(float tmin, float tmax, float shadow, float ambient, float from_heat, bool white_world,
                           float flame_strength, float out[4]) {
    static Scene s;
    smoke_sim_force_cpu(true);
    int dom = smoke_test_scene(&s, true);
    smoke_scene_goto(&s, 14);
    int m = scene_add_material(&s, "Fire");
    NodeTree* t = s.materials[m].tree;
    nodetree_init(t);
    int o = nodetree_add_node(t, NODE_OUTPUT_MATERIAL, 400, 0), f = nodetree_add_node(t, NODE_VOLUME_FIRE, 0, 0);
    nodetree_link(t, f, 0, o, 1);
    Node* n = &t->nodes[f];
    if (tmin > 0.0f) n->in[6][0] = tmin, n->in[7][0] = tmax;
    if (shadow >= 0.0f) n->in[9][0] = shadow;
    if (ambient >= 0.0f) n->in[10][0] = ambient;
    if (from_heat >= 0.0f) n->in[11][0] = from_heat;
    if (flame_strength >= 0.0f) n->in[4][0] = flame_strength;
    object_set_material(&s.objects[dom], m);
    float wc = white_world ? 1.0f : 0.0f;
    s.render.world_color[0] = s.render.world_color[1] = s.render.world_color[2] = wc;
    RenderCamera cam = cam_down(v3(0, 0, 8), 1.0f, 40, 40);
    cam.pos = v3(0, -8, 1.0f);
    cam.fwd = v3(0, 1, 0);
    cam.up = v3(0, 0, 1);
    cam.right = v3(1, 0, 0);
    float* img = cpu_image(&s, &cam, 32);
    double c[3] = { 0, 0, 0 }, all = 0.0;
    int nf = 0;
    for (int i = 0; img && i < 40 * 40; i++) {
        float* p = img + i * 3;
        all += (p[0] + p[1] + p[2]) / 3.0;
        if (p[0] > 0.2f) {
            for (int k = 0; k < 3; k++) c[k] += p[k];
            nf++;
        }
    }
    for (int k = 0; k < 3; k++) out[k] = nf ? (float)(c[k] / nf) : 0.0f;
    out[3] = (float)(all / (40 * 40));
    free(img);
    scene_clear(&s);
    smoke_sim_force_cpu(false);
}

static void test_s1_fire(void) {
    printf("shading-s1: fogo laranja-amarelo e as opções da fumaça\n");
    const NodeDef* d = node_def(NODE_VOLUME_FIRE);
    CHECK(d && d->nin == NIN_VOLUME_FIRE, "node Fogo com %d entradas", d ? d->nin : -1);
    if (!d || d->nin != NIN_VOLUME_FIRE) return;
    // the viewport's ramp (smoke_fire_ramp) is the kernel's: same temperatures as the node, hotter fast
    float hot[3], mid[3], cool[3];
    smoke_fire_ramp(0, 1.0f, hot);
    smoke_fire_ramp(0, 0.5f, mid);
    smoke_fire_ramp(0, 0.1f, cool);
    printf("  rampa: 1,0 %.3f %.3f %.3f; 0,5 %.3f %.3f %.3f; 0,1 %.3f %.3f %.3f (%.0f K a %.0f K)\n", hot[0], hot[1], hot[2],
           mid[0], mid[1], mid[2], cool[0], cool[1], cool[2], d->in[6].def[0], d->in[7].def[0]);
    CHECK(hot[1] / hot[0] > 0.4f, "núcleo laranja-amarelo (G/R %.2f)", hot[1] / hot[0]);
    CHECK(mid[1] / mid[0] > 0.28f && mid[1] / mid[0] < 0.6f && mid[2] / mid[0] < 0.2f, "meio da chama laranja (G/R %.2f, B/R %.2f)", mid[1] / mid[0],
          mid[2] / mid[0]);
    CHECK(cool[1] / cool[0] < mid[1] / mid[0], "borda mais vermelha que o meio");
    // The simulated fire: the flame pixels orange (G/R of the mean), yellower than a red fire
    float now[4], before[4];
    s1_fire_render(-1, -1, -1, -1, -1, false, -1, now);
    s1_fire_render(1000.0f, 1800.0f, -1, -1, -1, false, -1, before); // a red fire
    printf("  chama: agora %.3f %.3f %.3f (G/R %.2f), com 1000-1800 K %.3f %.3f %.3f (G/R %.2f)\n", now[0], now[1], now[2],
           now[1] / fmaxf(now[0], 1e-6f), before[0], before[1], before[2], before[1] / fmaxf(before[0], 1e-6f));
    CHECK(now[0] > 0.2f && now[1] / now[0] > 0.3f, "a chama simulada é laranja-amarela (G/R %.2f)", now[1] / fmaxf(now[0], 1e-6f));
    CHECK(now[1] / fmaxf(now[0], 1e-6f) > before[1] / fmaxf(before[0], 1e-6f) + 0.05f, "mais amarela que uma chama de 1000-1800 K");
    // The smoke against a white World without the flame: Smoke Shadow darkens it, From Heat adds the hot air
    float s0[4], s1[4], h0[4], h1[4], a0[4], a1[4];
    s1_fire_render(-1, -1, 0.0f, -1, 0.0f, true, 0.0f, s0);
    s1_fire_render(-1, -1, 1.0f, -1, 0.0f, true, 0.0f, s1);
    s1_fire_render(-1, -1, 0.5f, -1, 0.0f, true, 0.0f, h0);
    s1_fire_render(-1, -1, 0.5f, -1, 3.0f, true, 0.0f, h1);
    s1_fire_render(-1, -1, 0.5f, 0.0f, -1, false, 0.0f, a0);
    s1_fire_render(-1, -1, 0.5f, 4.0f, -1, false, 0.0f, a1);
    printf("  fumaça no mundo branco: sombra 0 %.4f, sombra 1 %.4f; calor 0 %.4f, calor 3 %.4f; luz própria 0 %.4f, 4 %.4f\n",
           s0[3], s1[3], h0[3], h1[3], a0[3], a1[3]);
    CHECK(s1[3] < s0[3] - 0.005f, "Sombra da fumaça escurece (%.4f -> %.4f)", s0[3], s1[3]);
    CHECK(h1[3] < h0[3] - 0.005f, "Fumaça do calor mostra o ar quente (%.4f -> %.4f)", h0[3], h1[3]);
    CHECK(a1[3] > a0[3] + 0.002f, "Luz própria da fumaça a mostra no escuro (%.4f -> %.4f)", a0[3], a1[3]);
}

// --- Files: .tlend v75 (and a Noise saved before it), Blender's .blend ---

static int s1_find(const NodeTree* t, int type, int nth) {
    for (int i = 0; t && i < t->node_count; i++)
        if (t->nodes[i].type == type && nth-- == 0) return i;
    return -1;
}

static const NodeTree* s1_material(const Scene* s, const char* name) {
    for (int i = 0; i < s->material_count; i++)
        if (strcmp(s->materials[i].name, name) == 0) return s->materials[i].tree;
    return NULL;
}

// The material of tools/s1_blend.py, checked on a tree read from a file (v40 = Blender 4.0: no Noise types)
static void s1_check_blend_tree(const NodeTree* t, const char* what, bool v40) {
    int b = s1_find(t, NODE_BSDF_PRINCIPLED, 0), ss = s1_find(t, NODE_SUBSURFACE_SCATTERING, 0), nz = s1_find(t, NODE_TEX_NOISE, 0);
    CHECK(b >= 0 && t->nodes[b].prop[1] == SSS_RANDOM_WALK_SKIN && fabsf(t->nodes[b].in[7][0] - 0.75f) < 1e-5f &&
              fabsf(t->nodes[b].in[9][0] - 0.2f) < 1e-5f && fabsf(t->nodes[b].in[11][0] - 0.3f) < 1e-5f &&
              fabsf(t->nodes[b].in[8][0] - 0.9f) < 1e-5f && fabsf(t->nodes[b].in[8][2] - 0.2f) < 1e-5f,
          "%s: Principled com Random Walk (Skin), peso 0,75, escala 0,2, anisotropia 0,3, raio 0,9/0,3/0,2", what);
    bool sss_ok = ss >= 0 && t->nodes[ss].prop[0] == SSS_BURLEY && fabsf(t->nodes[ss].in[1][0] - 0.4f) < 1e-5f &&
                  fabsf(t->nodes[ss].in[3][0] - 1.33f) < 1e-5f;
    if (!v40) sss_ok = sss_ok && fabsf(t->nodes[ss].in[4][0] - 0.6f) < 1e-5f; // 4.0 has no Roughness on this node
    CHECK(sss_ok,
          "%s: Espalhamento subsuperficial Christensen-Burley (escala 0,4, IOR 1,33, rugosidade 0,6; lido: método %d, %.3g, %.3g, %.3g)", what,
          ss >= 0 ? t->nodes[ss].prop[0] : -1, ss >= 0 ? t->nodes[ss].in[1][0] : 0.0f, ss >= 0 ? t->nodes[ss].in[3][0] : 0.0f,
          ss >= 0 ? t->nodes[ss].in[4][0] : 0.0f);
    bool noise = nz >= 0 && t->nodes[nz].prop[0] == 3 && fabsf(t->nodes[nz].in[1][0] - 1.25f) < 1e-5f &&
                 fabsf(t->nodes[nz].in[3][0] - 3.5f) < 1e-5f;
    if (!v40)
        noise = noise && t->nodes[nz].prop[1] == NOISE_RIDGED_MULTIFRACTAL && t->nodes[nz].prop[2] == 0 &&
                fabsf(t->nodes[nz].in[6][0] - 0.9f) < 1e-5f && fabsf(t->nodes[nz].in[7][0] - 1.7f) < 1e-5f;
    CHECK(noise, "%s: Noise 4D (W 1,25, detalhe 3,5%s)", what,
          v40 ? "" : ", Multifractal com cristas sem normalizar, Offset 0,9, Gain 1,7");
}

// Rewrites the first Noise of a .tlend as the 6-input node saved before v75 (Normalize off)
static bool s1_write_legacy_noise(const char* path) {
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* text = calloc((size_t)len + 1, 1);
    bool ok = text && fread(text, 1, (size_t)len, f) == (size_t)len;
    fclose(f);
    char* at = ok ? strstr(text, "node ShaderNodeTexNoise ") : NULL;
    float x = 0, y = 0;
    unsigned pan = 0;
    int q[4], nin = 0;
    ok = at && sscanf(at, "node ShaderNodeTexNoise %f %f %u %d %d %d %d %d", &x, &y, &pan, &q[0], &q[1], &q[2], &q[3], &nin) == 8 &&
         nin == NIN_TEX_NOISE;
    char* c = ok ? strchr(at, '\n') : NULL;
    for (int k = 0; c && k < nin; k++) c = strchr(c + 1, '\n'); // its inputs (the value and ramp lines stay)
    FILE* w = c ? fopen(path, "wb") : NULL;
    if (w) {
        fwrite(text, 1, (size_t)(at - text), w);
        fprintf(w, "node ShaderNodeTexNoise %g %g %u 0 0 0 0 6\n", x, y, pan);
        fputs("in 0 0 0 0\nin 6.5 0 0 0\nin 3 0 0 0\nin 0.4 0 0 0\nin 2.5 0 0 0\nin 0.2 0 0 0\n", w);
        fwrite(c + 1, 1, (size_t)(text + len - (c + 1)), w);
        fclose(w);
    }
    free(text);
    return w != NULL;
}

static void test_s1_files(void) {
    printf("shading-s1: .tlend v75 e .blend\n");
    static Scene a, b;
    scene_init_empty(&a);
    int m = mat_new(&a, "S1");
    NodeTree* t = a.materials[m].tree;
    int p = nadd(t, NODE_BSDF_PRINCIPLED), ss = nadd(t, NODE_SUBSURFACE_SCATTERING), nz = nadd(t, NODE_TEX_NOISE);
    int mx = nadd(t, NODE_MIX_SHADER), o = nadd(t, NODE_OUTPUT_MATERIAL);
    t->nodes[p].prop[1] = SSS_RANDOM_WALK_SKIN, t->nodes[p].in[7][0] = 0.6f;
    t->nodes[ss].prop[0] = SSS_BURLEY, t->nodes[ss].in[1][0] = 0.25f;
    t->nodes[nz].prop[0] = 0, t->nodes[nz].prop[1] = NOISE_HETERO_TERRAIN, t->nodes[nz].prop[2] = 0;
    t->nodes[nz].in[1][0] = 2.5f, t->nodes[nz].in[6][0] = 0.4f, t->nodes[nz].in[8][0] = 0.7f;
    nlink(t, p, 0, mx, 1);
    nlink(t, ss, 0, mx, 2);
    nlink(t, nz, 0, mx, 0);
    nlink(t, mx, 0, o, 0);
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    const char* path = "tlender_test_s1.tlend";
    CHECK(scene_save_file(&a, &v, path, err, sizeof err), "salvar: %s", err);
    CHECK(scene_load_file(&b, NULL, path, err, sizeof err), "abrir: %s", err);
    const NodeTree* bt = b.material_count == 1 ? b.materials[0].tree : NULL;
    int bp = s1_find(bt, NODE_BSDF_PRINCIPLED, 0), bs = s1_find(bt, NODE_SUBSURFACE_SCATTERING, 0), bn = s1_find(bt, NODE_TEX_NOISE, 0);
    CHECK(bp >= 0 && bs >= 0 && bn >= 0 && bt->nodes[bp].prop[1] == SSS_RANDOM_WALK_SKIN && bt->nodes[bs].prop[0] == SSS_BURLEY &&
              fabsf(bt->nodes[bs].in[1][0] - 0.25f) < 1e-6f && bt->nodes[bn].prop[0] == 0 &&
              bt->nodes[bn].prop[1] == NOISE_HETERO_TERRAIN && bt->nodes[bn].prop[2] == 0 &&
              fabsf(bt->nodes[bn].in[1][0] - 2.5f) < 1e-6f && fabsf(bt->nodes[bn].in[6][0] - 0.4f) < 1e-6f &&
              fabsf(bt->nodes[bn].in[8][0] - 0.7f) < 1e-6f && bt->link_count == 4,
          "v75: os métodos da subsuperfície, as dimensões, o tipo e as entradas novas do Noise voltam");
    scene_clear(&b);
    CHECK(s1_write_legacy_noise(path), "arquivo com o Noise de antes montado");
    CHECK(scene_load_file(&b, NULL, path, err, sizeof err), "abrir o Noise de antes: %s", err);
    bt = b.material_count == 1 ? b.materials[0].tree : NULL;
    bn = s1_find(bt, NODE_TEX_NOISE, 0);
    CHECK(bn >= 0 && bt->nodes[bn].prop[0] == 2 && bt->nodes[bn].prop[1] == NOISE_FBM && bt->nodes[bn].prop[2] == 0 &&
              fabsf(bt->nodes[bn].in[2][0] - 6.5f) < 1e-6f && fabsf(bt->nodes[bn].in[3][0] - 3.0f) < 1e-6f &&
              fabsf(bt->nodes[bn].in[4][0] - 0.4f) < 1e-6f && fabsf(bt->nodes[bn].in[5][0] - 2.5f) < 1e-6f &&
              fabsf(bt->nodes[bn].in[8][0] - 0.2f) < 1e-6f && bt->nodes[bn].in[1][0] == 0.0f && bt->nodes[bn].in[7][0] == 1.0f,
          "Noise de antes: 3D fBM, Escala/Detalhe/Rugosidade/Lacunaridade/Distorção nos lugares novos, sem normalizar");
    scene_clear(&a);
    scene_clear(&b);
    remove(path);
    // Blender 4.0 and 5.1 files (tools/s1_blend.py)
    static const char* const tags[] = { "v400", "v501" };
    for (int k = 0; k < 2; k++) {
        char bpath[512];
        snprintf(bpath, sizeof bpath, "%s/tests/data/shading_s1/s1_%s.blend", TLENDER_SOURCE_DIR, tags[k]);
        static Scene s;
        scene_init_empty(&s);
        BlendImport imp;
        BlendImportOptions opt;
        blend_import_options_default(&opt);
        bool ok = blend_import_file(&s, bpath, &opt, &imp, err, sizeof err);
        CHECK(ok, "%s: importar: %s", tags[k], err);
        const NodeTree* it = ok ? s1_material(&s, "S1") : NULL;
        s1_check_blend_tree(it, tags[k], k == 0);
        if (ok) blend_import_free(&imp);
        static const int targets[] = { 400, 402, 405, 500, 501, 503 };
        for (int tv = 0; ok && it && k == 1 && tv < 6; tv++) {
            BlendExportOptions eo;
            blend_export_options_default(&eo);
            eo.target_version = targets[tv];
            BlendExportReport rep;
            char xp[64];
            snprintf(xp, sizeof xp, "tlender_test_s1_%d.blend", targets[tv]);
            bool ex = blend_export_file(&s, xp, &eo, &rep, err, sizeof err);
            CHECK(ex, "exportar para o Blender %d: %s", targets[tv], err);
            static Scene r;
            scene_init_empty(&r);
            BlendImport ri;
            bool rd = ex && blend_import_file(&r, xp, &opt, &ri, err, sizeof err);
            char what[64];
            snprintf(what, sizeof what, "Blender %d e de volta", targets[tv]);
            s1_check_blend_tree(rd ? s1_material(&r, "S1") : NULL, what, targets[tv] == 400);
            if (rd) blend_import_free(&ri);
            scene_clear(&r);
            if (!getenv("TLENDER_S1_KEEP")) remove(xp);
        }
        scene_clear(&s);
    }
}

static void test_shading_s1_all(void) { // the GPU parts need g_gpu_ok (the suite sets it)
    test_s1_noise_kernel();
    test_s1_files();
    test_s1_fire();
    test_s1_sss_basics();
    test_s1_cycles();
}

static int test_shading_s1_main(void) {
    char err[256] = "";
    g_gpu_ok = test_gpu_device(err, sizeof err);
    if (!g_gpu_ok) printf("  (sem GPU: %s)\n", err);
    test_shading_s1_all();
    if (g_gpu_ok) {
        gpu_device_destroy(&g_gpu);
        g_gpu_ok = false;
    }
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}

// A scene for the app (tlender_tests shading-s1-scene <file>): a skin sphere (Random Walk (Skin)), a jade cube
// (the Subsurface Scattering node), a floor with a 4D ridged Noise, a campfire with its smoke, a sun and a camera.
static int shading_s1_scene(const char* path) {
    static Scene s;
    scene_init_empty(&s);
    s.render.world_color[0] = s.render.world_color[1] = s.render.world_color[2] = 0.05f;
    int sp = scene_add_primitive(&s, PRIM_UV_SPHERE, v3(-2.0f, 0, 1.0f));
    mesh_set_smooth(&s.meshes[s.objects[sp].mesh], true);
    int m = mat_new(&s, "Pele");
    NodeTree* t = s.materials[m].tree;
    int b = nadd(t, NODE_BSDF_PRINCIPLED), o = nodetree_add_node(t, NODE_OUTPUT_MATERIAL, 400.0f, 0.0f);
    nset(t, b, 0, 0.8f, 0.55f, 0.45f);
    t->nodes[b].in[7][0] = 1.0f, t->nodes[b].in[9][0] = 0.1f, t->nodes[b].prop[1] = SSS_RANDOM_WALK_SKIN;
    nlink(t, b, 0, o, 0);
    object_set_material(&s.objects[sp], m);
    int cu = scene_add_primitive(&s, PRIM_CUBE, v3(0.5f, 0, 0.8f));
    s.objects[cu].scale = v3(0.8f, 0.8f, 0.8f);
    m = mat_new(&s, "Jade");
    t = s.materials[m].tree;
    int ss = nadd(t, NODE_SUBSURFACE_SCATTERING);
    o = nodetree_add_node(t, NODE_OUTPUT_MATERIAL, 400.0f, 0.0f);
    nset(t, ss, 0, 0.3f, 0.8f, 0.45f);
    t->nodes[ss].in[1][0] = 0.3f;
    nlink(t, ss, 0, o, 0);
    object_set_material(&s.objects[cu], m);
    int fl = scene_add_primitive(&s, PRIM_PLANE, v3(0, 0, 0));
    s.objects[fl].scale = v3(6, 6, 1);
    m = mat_new(&s, "Chão de ruído 4D");
    t = s.materials[m].tree;
    int nz = nodetree_add_node(t, NODE_TEX_NOISE, -300.0f, 0.0f), fb = nadd(t, NODE_BSDF_PRINCIPLED);
    o = nodetree_add_node(t, NODE_OUTPUT_MATERIAL, 400.0f, 0.0f);
    t->nodes[nz].prop[0] = 3, t->nodes[nz].prop[1] = NOISE_RIDGED_MULTIFRACTAL;
    t->nodes[nz].in[1][0] = 0.7f, t->nodes[nz].in[2][0] = 3.0f, t->nodes[nz].in[3][0] = 4.0f;
    nlink(t, nz, 1, fb, 0);
    nlink(t, fb, 0, o, 0);
    object_set_material(&s.objects[fl], m);
    smoke_preset_apply(&s, smoke_preset_find("campfire"), v3(3.0f, 0, 0), NULL);
    int sun = scene_add_light_type(&s, v3(0, 0, 6), LIGHT_SUN);
    s.objects[sun].rot = v3(TL_DEG2RAD(40.0f), 0.0f, TL_DEG2RAD(30.0f));
    s.objects[sun].light_power_w = 3.0f;
    scene_add_camera(&s, v3(0.5f, -9.0f, 2.5f), v3(TL_DEG2RAD(80.0f), 0.0f, 0.0f));
    scene_evaluate(&s, -1);
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    bool ok = scene_save_file(&s, &v, path, err, sizeof err);
    printf("%s: %s\n", path, ok ? "gravado" : err);
    scene_clear(&s);
    return ok ? 0 : 1;
}
