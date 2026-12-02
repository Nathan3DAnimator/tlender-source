// The World as a node tree (world.h, kernel/kernel_world.h): node types, the constant fast path, float images (.hdr,
// OpenEXR in every codec, RGBE), worlds against Cycles 5.1 (tests/data/world/cycles_world.txt from tools/cycles_world.py:
// the Environment Texture's projections seen directly, a plane lit only by an HDRI with a sun, a procedural world with
// Light Path), CPU x GPU, importance sampling (same mean, less noise), .tlend v54 and .blend (import from Blender 5.1,
// export to the 6 targets and back). Included by test_core.c after test_simnodes.c (mat_new, nadd, nlink, cpu_image...).
#include "world.h"
#include "image_hdr.h"
#include "imageout.h"
#include "node_preview.h"
#include "world_preview.h"
#include "volume_object.h"

static NodeTree* world_tree_new(Scene* s) {
    world_free(&s->world);
    s->world.tree = malloc(sizeof *s->world.tree);
    nodetree_init(s->world.tree);
    return s->world.tree;
}

static char g_env_path[700];

// An HDRI world: Environment Texture (env.hdr) -> Background -> World Output.
static void world_env(Scene* s, int projection) {
    NodeTree* t = world_tree_new(s);
    int tex = nadd(t, NODE_TEX_ENVIRONMENT), bg = nadd(t, NODE_BACKGROUND), o = nadd(t, NODE_OUTPUT_WORLD);
    snprintf(t->nodes[tex].image, sizeof t->nodes[tex].image, "%s", g_env_path);
    t->nodes[tex].prop[1] = projection;
    t->nodes[tex].x = -620, t->nodes[bg].x = -260, t->nodes[o].x = 40;
    nlink(t, tex, 0, bg, 0);
    nlink(t, bg, 0, o, 0);
}

// The procedural world of tools/cycles_world.py: a gradient up Z for the light, red for the camera.
static void world_procedural(Scene* s) {
    NodeTree* t = world_tree_new(s);
    int tc = nadd(t, NODE_TEX_COORD), map = nadd(t, NODE_MAPPING), gr = nadd(t, NODE_TEX_GRADIENT);
    int ramp = nadd(t, NODE_COLOR_RAMP), lp = nadd(t, NODE_LIGHT_PATH), mix = nadd(t, NODE_MIX);
    int bg = nadd(t, NODE_BACKGROUND), o = nadd(t, NODE_OUTPUT_WORLD);
    t->nodes[map].in[2][1] = -(float)TL_PI * 0.5f;
    Node* r = &t->nodes[ramp];
    r->ramp_count = 2;
    float stops[2][5] = { { 0.0f, 0.05f, 0.1f, 0.3f, 1.0f }, { 1.0f, 2.0f, 1.6f, 1.0f, 1.0f } };
    memcpy(r->ramp, stops, sizeof stops);
    Node* m = &t->nodes[mix];
    m->prop[0] = MIX_DATA_COLOR;
    nset(t, mix, 6, 0.9f, 0.1f, 0.1f); // B color
    t->nodes[bg].in[1][0] = 1.5f;
    nlink(t, tc, 0, map, 0);
    nlink(t, map, 0, gr, 0);
    nlink(t, gr, 1, ramp, 0);
    nlink(t, ramp, 0, mix, 5);
    nlink(t, lp, 0, mix, 0);
    nlink(t, mix, 2, bg, 0);
    nlink(t, bg, 0, o, 0);
}

// --- Nodes, the constant path, the default tree ---

static void test_world_defs(void) {
    printf("world: nodes, árvore padrão e mundo constante\n");
    const NodeDef* a = node_def_by_idname("ShaderNodeOutputWorld");
    const NodeDef* b = node_def_by_idname("ShaderNodeBackground");
    const NodeDef* c = node_def_by_idname("ShaderNodeTexEnvironment");
    CHECK(a && a->nin == 2 && b && b->nin == 2 && b->nout == 1 && c && c->nin == NIN_TEX_ENVIRONMENT &&
              c->nout == NOUT_TEX_ENVIRONMENT && c->nprops == 3,
          "Saída do mundo, Fundo e Textura de ambiente com os sockets do Blender");
    Node n;
    node_init(&n, NODE_BACKGROUND);
    CHECK(fabsf(n.in[0][0] - 0.8f) < 1e-6f && fabsf(n.in[1][0] - 1.0f) < 1e-6f, "Fundo: cor 0,8 e intensidade 1");
    CHECK(node_type_in_world(NODE_BACKGROUND) && node_type_in_world(NODE_TEX_ENVIRONMENT) && node_type_in_world(NODE_MAPPING) &&
              !node_type_in_world(NODE_BSDF_PRINCIPLED) && !node_type_in_world(NODE_OUTPUT_MATERIAL) &&
              node_type_in_material(NODE_TEX_ENVIRONMENT) && !node_type_in_material(NODE_BACKGROUND) &&
              !node_type_in_material(NODE_OUTPUT_WORLD),
          "o menu Adicionar do mundo e o do material oferecem os tipos certos");
    static Scene s;
    scene_init_empty(&s);
    float rgb[3];
    s.render.world_color[0] = 0.2f, s.render.world_color[1] = 0.3f, s.render.world_color[2] = 0.4f;
    s.render.world_strength = 2.0f;
    CHECK(world_constant_radiance(&s.world, &s.render, rgb) && fabsf(rgb[1] - 0.6f) < 1e-6f, "sem árvore: a cor × a força");
    CHECK(world_ensure_tree(&s.world, &s.render) && world_background_node(s.world.tree) >= 0, "árvore padrão: Fundo -> Saída");
    s.render.world_color[1] = 0.9f; // the tree is what renders now
    CHECK(world_constant_radiance(&s.world, &s.render, rgb) && fabsf(rgb[1] - 0.6f) < 1e-6f && fabsf(rgb[2] - 0.8f) < 1e-6f,
          "a árvore padrão tem a cor antiga (constante, o caminho rápido)");
    world_set_color(&s.world, &s.render, (const float[3]){ 1.0f, 0.5f, 0.25f }, 1.0f);
    CHECK(world_constant_radiance(&s.world, &s.render, rgb) && fabsf(rgb[1] - 0.5f) < 1e-6f, "world_set_color muda o Fundo");
    world_env(&s, ENV_EQUIRECTANGULAR);
    CHECK(!world_constant_radiance(&s.world, &s.render, rgb), "uma textura de ambiente não é constante");
    CHECK(world_map_width(&s.world, 4096) == 1024 && world_map_width(&s.world, 0) == 256, "mapa Automático: 1024 para 4K, 256 sem imagem");
    s.world.sampling = WORLD_SAMPLING_NONE;
    CHECK(world_map_width(&s.world, 4096) == 0, "Amostragem Nenhuma: sem mapa");
    // the World's tree compiles like a material: its Background is an emission
    SvmCompiled cp;
    world_procedural(&s);
    svm_compile_world(s.world.tree, &cp, NULL, NULL);
    CHECK(cp.ok && cp.surface_entry >= 0 && cp.volume_entry < 0, "o mundo procedural compila (programa de superfície)");
    svm_compiled_free(&cp);
    scene_clear(&s);
}

// --- Float images ---

static void test_world_hdr_files(void) {
    printf("world: imagens HDR (.hdr, OpenEXR em todos os codecs, RGBE)\n");
    // RGBE: 8-bit mantissas, the largest channel within 1/128
    float worst = 0.0f;
    for (int i = 0; i < 2000; i++) {
        float v[3] = { powf(2.0f, (float)(i % 41) - 20.0f) * (1.0f + 0.37f * (float)(i % 7)), 0.3f * (float)(i % 13), 1e-3f * (float)i };
        uint32_t p = rgbe_from_float(v[0], v[1], v[2]);
        int e = (int)(p >> 24);
        float f = e ? ldexpf(1.0f, e - 136) : 0.0f, m = fmaxf(v[0], fmaxf(v[1], v[2]));
        for (int k = 0; k < 3; k++) {
            float d = (((float)((p >> (8 * k)) & 255) + 0.5f) * f - v[k]) / m;
            worst = fmaxf(worst, fabsf(d));
        }
    }
    CHECK(worst < 1.0f / 128.0f, "RGBE: erro relativo ao maior canal %.5f", worst);
    // the HDRI Blender saved (Radiance with run-length scanlines): the pixels of the script's formula
    int w = 0, h = 0;
    char err[160] = "";
    float* px = hdr_read_rgba(g_env_path, &w, &h, err, sizeof err);
    CHECK(px && w == 256 && h == 128, "env.hdr do Blender: %dx%d %s", w, h, err);
    double e = 0.0;
    for (int y = 0; px && y < h; y += 7)
        for (int x = 0; x < w; x += 5) {
            float u = (x + 0.5f) / w, v = 1.0f - (y + 0.5f) / h; // top row first
            float k = 0.2f + 1.3f * v * v;
            float c[3] = { (0.5f + 0.5f * cosf(2 * TL_PI * u)) * k, (0.5f + 0.5f * cosf(2 * TL_PI * (u - 1.0f / 3.0f))) * k,
                           (0.5f + 0.5f * cosf(2 * TL_PI * (u - 2.0f / 3.0f))) * k };
            if (v > 0.70f && v < 0.74f) c[0] *= 0.3f, c[1] *= 0.3f, c[2] *= 0.3f;
            if (fabsf(u - 0.3f) < 0.012f && fabsf(v - 0.8f) < 0.024f) c[0] = 60.0f, c[1] = 55.0f, c[2] = 40.0f;
            const float* p = px + ((size_t)y * w + x) * 4;
            float m = fmaxf(c[0], fmaxf(c[1], fmaxf(c[2], 0.05f)));
            for (int i = 0; i < 3; i++) e = fmax(e, fabs(p[i] - c[i]) / m);
            if (getenv("TLENDER_WORLD_VERBOSE") && (x == 0 || x == 125) && y < 30) printf("  (%d,%d) %.4f %.4f %.4f x %.4f %.4f %.4f\n", x, y, p[0], p[1], p[2], c[0], c[1], c[2]);
        }
    CHECK(px && e < 0.02, "env.hdr: os pixels da fórmula (erro relativo %.4f)", e);
    free(px);
    // our writers read back: Radiance and OpenEXR (none, RLE, ZIPS, ZIP, PIZ; half and float; RGBA and gray)
    enum { IW = 37, IH = 29 };
    float lin[IW * IH * 3], disp[IW * IH * 3], alpha[IW * IH];
    for (int i = 0; i < IW * IH; i++) {
        lin[i * 3] = 0.01f * (float)(i % 97);
        lin[i * 3 + 1] = (float)((i * 7) % 23) * 0.4f;
        lin[i * 3 + 2] = i % 11 == 0 ? 120.0f : 0.25f;
        disp[i * 3] = disp[i * 3 + 1] = disp[i * 3 + 2] = 0.5f;
        alpha[i] = (float)(i % 5) * 0.25f;
    }
    OutImage im = { IW, IH, lin, disp, alpha, NULL };
    for (int codec = 0; codec < EXR_CODEC_COUNT; codec++)
        for (int depth = 16; depth <= 32; depth += 16)
            for (int gray = 0; gray < 2; gray++) {
                OutputSettings o;
                output_settings_default(&o);
                o.file_format = IMF_OPEN_EXR;
                o.color_mode = gray ? IMC_BW : IMC_RGBA;
                o.color_depth = depth;
                o.exr_codec = codec;
                const char* path = "tlender_test_world.exr";
                bool ok = image_write(path, &im, &o, err, sizeof err);
                float* r = ok ? hdr_read_rgba(path, &w, &h, err, sizeof err) : NULL;
                double we = r ? 0.0 : 1e9;
                for (int y = 0; r && y < IH; y++)
                    for (int x = 0; x < IW; x++) {
                        const float* q = r + ((size_t)y * IW + x) * 4;
                        const float* l = lin + ((size_t)y * IW + x) * 3;
                        float g = 0.2126f * l[0] + 0.7152f * l[1] + 0.0722f * l[2];
                        for (int k = 0; k < 3; k++) {
                            float want = gray ? g : l[k];
                            we = fmax(we, fabs(q[k] - want) / fmax(fabs(want), 1.0));
                        }
                        if (!gray) we = fmax(we, fabs(q[3] - alpha[y * IW + x]));
                    }
                CHECK(r && w == IW && h == IH && we < (depth == 16 ? 2e-3 : 1e-6), "OpenEXR codec %d, %d bits%s: lido de volta (erro %.2g) %s",
                      codec, depth, gray ? ", Y" : "", we, r ? "" : err);
                free(r);
                tl_remove_file(path);
            }
    float rgba[IW * IH * 4];
    for (int i = 0; i < IW * IH; i++) memcpy(rgba + i * 4, lin + i * 3, sizeof(float) * 3), rgba[i * 4 + 3] = 1.0f;
    bool ok = hdr_write_radiance("tlender_test_world.hdr", rgba, IW, IH);
    float* r = ok ? hdr_read_rgba("tlender_test_world.hdr", &w, &h, err, sizeof err) : NULL;
    double we = r ? 0.0 : 1e9;
    for (int i = 0; r && i < IW * IH; i++) {
        float m = fmaxf(lin[i * 3], fmaxf(lin[i * 3 + 1], lin[i * 3 + 2]));
        for (int k = 0; k < 3; k++) we = fmax(we, fabs(r[i * 4 + k] - lin[i * 3 + k]) / fmaxf(m, 1e-3f));
    }
    CHECK(r && we < 1.0 / 128.0, "Radiance .hdr ida e volta (erro relativo %.4f)", we);
    free(r);
    tl_remove_file("tlender_test_world.hdr");
    // the image cache keeps float images as floats and RGBE texels
    image_cache_reload(g_env_path);
    const TlImage* ti = image_cache_get(g_env_path);
    int fmt = -1;
    const uint32_t* tx = ti ? image_kernel_texels(ti, IMAGE_TEXELS_RAW, &fmt) : NULL;
    CHECK(ti && ti->hdr && ti->rgbe && tx == ti->rgbe && fmt == KIMG_FORMAT_RGBE && ti->texels, "cache: floats, RGBE e uma vista sRGB de 8 bits");
}

// --- Against Cycles 5.1 ---

typedef struct WorldCase {
    char name[64];
    RenderCamera cam;
    float* ref; // blocks, the reference's rows from the top
} WorldCase;

static int world_ref_read(WorldCase** out, int* W, int* H, int* B) {
    char path[700];
    snprintf(path, sizeof path, "%s/tests/data/world/cycles_world.txt", TLENDER_SOURCE_DIR);
    FILE* f = fopen(path, "r");
    if (!f) return 0;
    int n = 0, spp = 0;
    if (fscanf(f, "%d %d %d %d %d", &n, W, H, B, &spp) != 5 || n <= 0 || n > 64) {
        fclose(f);
        return 0;
    }
    WorldCase* c = calloc((size_t)n, sizeof *c);
    int nb = (*W / *B) * (*H / *B);
    for (int i = 0; i < n; i++) {
        float v[14];
        int ortho = 0;
        if (fscanf(f, " case %63s cam", c[i].name) != 1) break;
        for (int k = 0; k < 12; k++) fscanf(f, "%f", &v[k]);
        fscanf(f, "%d %f", &ortho, &v[12]);
        RenderCamera* cam = &c[i].cam;
        cam->pos = v3(v[0], v[1], v[2]);
        cam->fwd = v3(v[3], v[4], v[5]);
        cam->up = v3(v[6], v[7], v[8]);
        cam->right = v3(v[9], v[10], v[11]);
        cam->half_w = cam->half_h = v[12];
        cam->ortho = ortho != 0;
        cam->width = *W;
        cam->height = *H;
        c[i].ref = malloc(sizeof(float) * 3 * (size_t)nb);
        for (int k = 0; k < nb * 3; k++)
            if (fscanf(f, "%f", &c[i].ref[k]) != 1) c[i].ref[k] = 0.0f;
    }
    fclose(f);
    *out = c;
    return n;
}

// The scene of a reference case: the world, and the diffuse plane facing the camera for the lit cases.
static void world_case_scene(Scene* s, const WorldCase* c) {
    empty_scene(s);
    s->render.max_bounces = 4;
    if (strncmp(c->name, "mirror_", 7) == 0) world_env(s, ENV_MIRROR_BALL);
    else if (strncmp(c->name, "proc_", 5) == 0) world_procedural(s);
    else world_env(s, ENV_EQUIRECTANGULAR);
    if (strncmp(c->name, "lit_", 4) == 0 || strcmp(c->name, "proc_lit") == 0) {
        int pl = scene_add_primitive(s, PRIM_PLANE, v3(0, 0, 0));
        vec3 n = v3_neg(c->cam.fwd); // Blender's plane rotated from +Z to the normal
        if (n.x > 0.5f) s->objects[pl].rot = v3(0, (float)TL_PI * 0.5f, 0);
        else if (n.y < -0.5f) s->objects[pl].rot = v3((float)TL_PI * 0.5f, 0, 0);
        int m = mat_new(s, "Diffuse");
        NodeTree* t = s->materials[m].tree;
        nodetree_default_material(t);
        int p = nodetree_surface_principled(t);
        nset(t, p, 0, 0.8f, 0.8f, 0.8f);
        t->nodes[p].in[2][0] = 1.0f;  // roughness
        t->nodes[p].in[12][0] = 0.0f; // no specular layer
        object_set_material(&s->objects[pl], m);
    }
    scene_evaluate(s, -1);
}

static void test_world_cycles(void) {
    printf("world: mundos de nodes contra o Cycles 5.1 (projeções, HDRI com sol, Caminho de luz)\n");
    WorldCase* cases = NULL;
    int W = 0, H = 0, B = 0;
    int n = world_ref_read(&cases, &W, &H, &B);
    CHECK(n == 15, "referência tests/data/world/cycles_world.txt (%d casos)", n);
    int gw = W / B, gh = H / B;
    for (int i = 0; i < n; i++) {
        static Scene s;
        world_case_scene(&s, &cases[i]);
        bool lit = strncmp(cases[i].name, "lit_", 4) == 0 || strcmp(cases[i].name, "proc_lit") == 0;
        int spp = lit ? 256 : 16;
        for (int dev = 0; dev < 2; dev++) {
            float* img = dev == 0 ? cpu_image(&s, &cases[i].cam, spp) : gpu_image(&s, &cases[i].cam, spp, NULL);
            if (!img) continue;
            double err = 0.0, ref_sum = 0.0, sum = 0.0, worst = 0.0;
            for (int by = 0; by < gh; by++)
                for (int bx = 0; bx < gw; bx++) {
                    float mean[3];
                    region_mean(img, W, bx * B, by * B, (bx + 1) * B, (by + 1) * B, mean);
                    for (int k = 0; k < 3; k++) {
                        float r = cases[i].ref[(by * gw + bx) * 3 + k];
                        double d = fabs((double)mean[k] - r) / fmax(r, 0.05);
                        err += d;
                        worst = fmax(worst, d);
                        ref_sum += r;
                        sum += mean[k];
                    }
                }
            err /= (double)(gw * gh * 3);
            double rel = fabs(sum - ref_sum) / fmax(ref_sum, 1e-6);
            printf("  %-10s %s: erro médio %.4f, pior %.3f, média %.4f x Cycles %.4f\n", cases[i].name, dev ? "GPU" : "CPU", err, worst,
                   sum / (gw * gh * 3), ref_sum / (gw * gh * 3));
            if (lit) // noise of both renders: the plane's mean
                CHECK(rel < 0.03, "%s (%s): média %.4f × Cycles %.4f (%.2f%%)", cases[i].name, dev ? "GPU" : "CPU",
                      sum / (gw * gh * 3), ref_sum / (gw * gh * 3), 100.0 * rel);
            else
                CHECK(err < 0.03 && worst < 0.35, "%s (%s): erro relativo médio %.4f, pior bloco %.3f", cases[i].name,
                      dev ? "GPU" : "CPU", err, worst);
            free(img);
        }
        scene_clear(&s);
    }
    for (int i = 0; i < n; i++) free(cases[i].ref);
    free(cases);
}

// --- Importance sampling: the same mean, less noise ---

static double image_noise(const float* a, const float* b, int n) { // the two renders' difference: their noise
    double d = 0.0;
    for (int i = 0; i < n * 3; i++) d += ((double)a[i] - b[i]) * ((double)a[i] - b[i]);
    return sqrt(d / (n * 3));
}

static void test_world_sampling(void) {
    printf("world: amostragem por importância do HDRI (a mesma média, menos ruído)\n");
    static Scene s;
    WorldCase c;
    memset(&c, 0, sizeof c);
    snprintf(c.name, sizeof c.name, "lit_up");
    c.cam = cam_down(v3(0, 0, 3), 0.5f, 24, 24);
    world_case_scene(&s, &c);
    s.world.sampling = WORLD_SAMPLING_AUTO;
    float* ref = cpu_image(&s, &c.cam, 1024);
    double m_ref = ref ? image_mean(ref, 24, 24) : -1.0;
    double mean[2], noise[2];
    for (int mode = 0; mode < 2; mode++) {
        s.world.sampling = mode == 0 ? WORLD_SAMPLING_NONE : WORLD_SAMPLING_AUTO;
        float* a = cpu_image(&s, &c.cam, 16);
        mean[mode] = a ? image_mean(a, 24, 24) : -1.0;
        noise[mode] = a && ref ? image_noise(a, ref, 24 * 24) : 1e9; // against the converged image
        free(a);
    }
    free(ref);
    printf("  sem mapa: média %.4f ruído %.4f; com mapa: média %.4f ruído %.4f; referência %.4f\n", mean[0], noise[0], mean[1],
           noise[1], m_ref);
    CHECK(noise[1] < 0.5 * noise[0], "o mapa de importância corta o ruído pela metade ou mais (%.4f × %.4f)", noise[1], noise[0]);
    CHECK(fabs(mean[1] - m_ref) < 0.03 * m_ref, "com o mapa a média é a mesma (%.4f × %.4f)", mean[1], m_ref);
    scene_clear(&s);
}

// --- Files ---

static bool world_trees_equal(const NodeTree* a, const NodeTree* b) {
    if (!a || !b || a->node_count != b->node_count || a->link_count != b->link_count) return false;
    for (int i = 0; i < a->node_count; i++) {
        const Node* x = &a->nodes[i];
        const Node* y = &b->nodes[i];
        if (x->type != y->type || memcmp(x->prop, y->prop, sizeof x->prop) != 0 || strcmp(x->image, y->image) != 0) return false;
        const NodeDef* d = node_def(x->type);
        for (int k = 0; k < d->nin; k++)
            for (int j = 0; j < 4; j++)
                if (fabsf(x->in[k][j] - y->in[k][j]) > 1e-5f) return false;
    }
    return memcmp(a->links, b->links, sizeof(NodeLink) * (size_t)a->link_count) == 0;
}

static void test_world_files(void) {
    printf("world: .tlend v54 e .blend (importar do Blender, exportar para as 6 versões)\n");
    static Scene s, r;
    empty_scene(&s);
    scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0));
    world_procedural(&s);
    snprintf(s.world.name, sizeof s.world.name, "Céu de teste");
    s.world.sampling = WORLD_SAMPLING_MANUAL;
    s.world.map_resolution = 512;
    int env = nadd(s.world.tree, NODE_TEX_ENVIRONMENT);
    snprintf(s.world.tree->nodes[env].image, sizeof s.world.tree->nodes[env].image, "%s", g_env_path);
    s.world.tree->nodes[env].prop[1] = ENV_MIRROR_BALL;
    char err[256] = "";
    const char* path = "tlender_test_world.tlend";
    static View3D view;
    view3d_init(&view);
    bool saved = scene_save_file(&s, &view, path, err, sizeof err);
    bool loaded = saved && scene_load_file(&r, NULL, path, err, sizeof err);
    CHECK(loaded && world_trees_equal(s.world.tree, r.world.tree) && r.world.sampling == WORLD_SAMPLING_MANUAL &&
              r.world.map_resolution == 512 && strcmp(r.world.name, "Céu de teste") == 0,
          ".tlend v54: a árvore do mundo, a amostragem e o nome voltam iguais %s", err);
    if (loaded) scene_clear(&r);
    tl_remove_file(path);
    // a file without the World line (v53 and before): the constant world, rendered like its default tree
    world_free(&s.world);
    s.render.world_color[0] = 0.3f;
    saved = scene_save_file(&s, &view, path, err, sizeof err);
    loaded = saved && scene_load_file(&r, NULL, path, err, sizeof err);
    CHECK(loaded && !r.world.tree && fabsf(r.render.world_color[0] - 0.3f) < 1e-6f, "sem árvore: a cor constante continua");
    if (loaded) scene_clear(&r);
    tl_remove_file(path);
    scene_clear(&s);

    // .blend: the procedural world saved by Blender 5.1 (tools/cycles_world.py)
    char bpath[700];
    snprintf(bpath, sizeof bpath, "%s/tests/data/world/world_v501.blend", TLENDER_SOURCE_DIR);
    empty_scene(&s);
    BlendImportOptions opt;
    blend_import_options_default(&opt);
    opt.append = false;
    BlendImport bi;
    bool ok = blend_import_file(&s, bpath, &opt, &bi, err, sizeof err);
    int types[8] = { 0 }, nt = 0;
    const int want[8] = { NODE_TEX_COORD, NODE_MAPPING, NODE_TEX_GRADIENT, NODE_COLOR_RAMP, NODE_LIGHT_PATH, NODE_MIX,
                          NODE_BACKGROUND, NODE_OUTPUT_WORLD };
    for (int i = 0; ok && s.world.tree && i < s.world.tree->node_count && nt < 8; i++) types[nt++] = s.world.tree->nodes[i].type;
    bool all = ok && s.world.tree && s.world.tree->link_count == 7;
    for (int k = 0; all && k < 8; k++) {
        bool found = false;
        for (int i = 0; i < nt; i++) found |= types[i] == want[k];
        all = all && found;
    }
    CHECK(all, "importar o mundo procedural do Blender 5.1: os 8 nodes e as 7 ligações %s", err);
    // and it renders like Cycles' proc_lit
    WorldCase* cases = NULL;
    int W, H, B, n = world_ref_read(&cases, &W, &H, &B);
    for (int i = 0; ok && i < n; i++) {
        if (strcmp(cases[i].name, "proc_view") != 0) continue;
        float* img = cpu_image(&s, &cases[i].cam, 16);
        double sum = 0.0, ref_sum = 0.0;
        for (int k = 0; img && k < W * H * 3; k++) sum += img[k];
        for (int k = 0; k < (W / B) * (H / B) * 3; k++) ref_sum += cases[i].ref[k] * B * B;
        CHECK(img && fabs(sum - ref_sum) < 0.03 * ref_sum, "o mundo importado renderiza como o Cycles (%.4f × %.4f)",
              sum / (W * H * 3), ref_sum / (W * H * 3));
        free(img);
    }
    for (int i = 0; i < n; i++) free(cases[i].ref);
    free(cases);
    if (ok) blend_import_free(&bi);
    scene_clear(&s);

    // export to every target and read back
    empty_scene(&s);
    scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0));
    world_procedural(&s);
    env = nadd(s.world.tree, NODE_TEX_ENVIRONMENT);
    snprintf(s.world.tree->nodes[env].image, sizeof s.world.tree->nodes[env].image, "%s", g_env_path);
    int bg = world_background_node(s.world.tree);
    if (bg >= 0) nlink(s.world.tree, env, 0, bg, 0);
    s.world.tree->nodes[env].prop[1] = ENV_MIRROR_BALL;
    for (int ti = 0; ti < blend_export_target_count(); ti++) {
        const BlendTarget* tg = blend_export_target(ti);
        char out[300];
        snprintf(out, sizeof out, "tlender_test_world_%d.blend", tg->version);
        BlendExportOptions eo;
        blend_export_options_default(&eo);
        eo.target_version = tg->version;
        BlendExportReport rep;
        bool ex = blend_export_file(&s, out, &eo, &rep, err, sizeof err);
        static Scene back;
        empty_scene(&back);
        BlendImportOptions io;
        blend_import_options_default(&io);
        io.append = false;
        BlendImport b2;
        bool im = ex && blend_import_file(&back, out, &io, &b2, err, sizeof err);
        int e2 = -1;
        for (int i = 0; im && back.world.tree && i < back.world.tree->node_count; i++)
            if (back.world.tree->nodes[i].type == NODE_TEX_ENVIRONMENT) e2 = i;
        bool same = im && back.world.tree && back.world.tree->node_count == s.world.tree->node_count &&
                    back.world.tree->link_count == s.world.tree->link_count && e2 >= 0 &&
                    back.world.tree->nodes[e2].prop[1] == ENV_MIRROR_BALL && back.world.tree->nodes[e2].image[0];
        CHECK(same, "exportar para o Blender %s e ler de volta: %d nodes, %d ligações, a textura de ambiente %s", tg->label,
              im && back.world.tree ? back.world.tree->node_count : -1, im && back.world.tree ? back.world.tree->link_count : -1, err);
        if (im) blend_import_free(&b2);
        scene_clear(&back);
        if (!getenv("TLENDER_WORLD_KEEP")) tl_remove_file(out);
    }
    scene_clear(&s);
}


// --- Node previews ---

static void test_world_previews(void) {
    printf("world: prévias dos nodes (render, hash da subárvore, em segundo plano)\n");
    static Scene s;
    empty_scene(&s);
    int m = mat_new(&s, "Prévia");
    NodeTree* t = s.materials[m].tree;
    int tc = nadd(t, NODE_TEX_COORD), noise = nadd(t, NODE_TEX_NOISE), bsdf = nadd(t, NODE_BSDF_PRINCIPLED);
    int out = nadd(t, NODE_OUTPUT_MATERIAL), val = nadd(t, NODE_VALUE);
    nlink(t, tc, 0, noise, 0);
    nlink(t, noise, 1, bsdf, 0);
    nlink(t, bsdf, 0, out, 0);
    t->nodes[val].value[0] = 0.25f;
    CHECK(node_preview_socket(&t->nodes[bsdf]) == 0 && node_preview_socket(&t->nodes[noise]) == 0 && node_preview_socket(&t->nodes[out]) < 0,
          "a saída mostrada: a do shader, a primeira; a Saída do material não tem prévia");
    enum { N = 64 };
    static uint8_t a[N * N * 4], b[N * N * 4];
    bool ok = node_preview_render(t, val, NODE_PREVIEW_PLANE, N, a);
    bool flat = ok;
    for (int i = 0; ok && i < N * N; i++) flat = flat && abs((int)a[i * 4] - 137) <= 1 && a[i * 4 + 3] == 255; // 0.25 in sRGB
    CHECK(flat, "Valor 0,25 no plano: a cor exata em todos os pixels (%d)", ok ? a[0] : -1);
    ok = node_preview_render(t, noise, NODE_PREVIEW_PLANE, N, a);
    int lo = 255, hi = 0;
    for (int i = 0; ok && i < N * N; i++) lo = a[i * 4] < lo ? a[i * 4] : lo, hi = a[i * 4] > hi ? a[i * 4] : hi;
    CHECK(ok && hi - lo > 40, "Ruído no plano: varia (%d..%d)", lo, hi);
    ok = node_preview_render(t, bsdf, NODE_PREVIEW_SPHERE, N, b);
    bool corner_clear = ok && b[3] == 0 && b[(N * N - 1) * 4 + 3] == 0;
    int center = ok ? b[((N / 2) * N + N / 2) * 4 + 3] : 0;
    int lit = ok ? b[((N / 4) * N + N / 3) * 4 + 1] : 0, dark = ok ? b[((3 * N / 4) * N + 3 * N / 4) * 4 + 1] : 0;
    CHECK(corner_clear && center == 255 && lit > dark, "BSDF na esfera: fora transparente, a luz de cima à esquerda (%d > %d)", lit, dark);
    // the hash: upstream values count, positions and labels don't, other branches don't
    uint64_t h0 = node_preview_hash(t, bsdf, 0, N);
    t->nodes[bsdf].x += 50.0f;
    snprintf(t->nodes[noise].label, sizeof t->nodes[noise].label, "rótulo");
    uint64_t h1 = node_preview_hash(t, bsdf, 0, N);
    t->nodes[val].value[0] = 0.75f; // not upstream of the BSDF
    uint64_t h2 = node_preview_hash(t, bsdf, 0, N);
    t->nodes[noise].in[2][0] = 9.0f; // the noise's scale
    uint64_t h3 = node_preview_hash(t, bsdf, 0, N);
    CHECK(h0 == h1 && h1 == h2 && h3 != h2 && node_preview_hash(t, bsdf, 1, N) != h3,
          "hash da subárvore: muda com a escala do ruído e a forma; não com posição, rótulo ou outro ramo");
    // in the background: the first request starts a job, the image comes when it is done
    bool done = false;
    const TlImage* im = node_preview_get(t, m, bsdf, NODE_PREVIEW_SPHERE, N, &done);
    CHECK(!done && !im && node_preview_jobs_running() == 1, "o primeiro pedido começa um trabalho (%d)", node_preview_jobs_running());
    double t0 = tl_time_seconds();
    while (!done && tl_time_seconds() - t0 < 10.0) {
        node_preview_tick();
        im = node_preview_get(t, m, bsdf, NODE_PREVIEW_SPHERE, N, &done);
    }
    CHECK(done && im && im->width == N && im->texels, "a prévia fica pronta em segundo plano (%.0f ms)", 1000.0 * (tl_time_seconds() - t0));
    int rev = im ? im->revision : -1;
    node_preview_get(t, m, bsdf, NODE_PREVIEW_SPHERE, N, &done);
    CHECK(done && node_preview_jobs_running() == 0 && im && im->revision == rev, "o mesmo hash: nada refeito");
    t->nodes[noise].in[2][0] = 2.0f;
    node_preview_get(t, m, bsdf, NODE_PREVIEW_SPHERE, N, &done);
    CHECK(!done && node_preview_jobs_running() == 1, "uma entrada mudou: refeita");
    node_preview_clear();
    // a preview not shown for ~10 s is dropped; closing the program afterwards freed its image again (relatório de
    // crash 2026-11-02: heap corrompido em node_preview_clear)
    t0 = tl_time_seconds();
    done = false;
    while (!done && tl_time_seconds() - t0 < 10.0) {
        node_preview_tick();
        node_preview_get(t, m, bsdf, NODE_PREVIEW_SPHERE, N, &done);
    }
    CHECK(done, "a prévia fica pronta de novo");
    for (int i = 0; i < 700; i++) node_preview_tick();
    node_preview_clear();
    CHECK(node_preview_jobs_running() == 0, "fechar depois de uma prévia esquecida: sem free duplo");
    // a World node: the Environment Texture's preview shows the HDRI
    world_env(&s, ENV_EQUIRECTANGULAR);
    ok = node_preview_render(s.world.tree, 0, NODE_PREVIEW_SPHERE, N, b);
    int sum = 0;
    for (int i = 0; ok && i < N * N; i++) sum += b[i * 4] + b[i * 4 + 1] + b[i * 4 + 2];
    CHECK(ok && sum > N * N * 40, "Textura de ambiente: a prévia mostra o HDRI");
    scene_clear(&s);
}

// --- Material Preview: the Scene World's fit and the volume of a material ---

static void test_world_preview_fit(void) {
    printf("world: Prévia do material com o mundo da cena e volumes\n");
    int W = world_preview_map_width(), H = world_preview_map_height();
    float* map = malloc(sizeof(float) * 3 * (size_t)W * H);
    for (int i = 0; i < W * H * 3; i++) map[i] = 0.5f;
    StudioHdri fit;
    CHECK(world_preview_fit_map(map, &fit) && fit.lobe_count == 0 && fabsf(fit.sky[0] - 0.5f) < 1e-4f && fabsf(fit.ground[2] - 0.5f) < 1e-4f,
          "mundo uniforme: o gradiente igual, sem lobos");
    // a sun: a bright cell up and toward +X
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            float v = (y + 0.5f) / H, u = (x + 0.5f) / W;
            float* c = map + ((size_t)y * W + x) * 3;
            c[0] = c[1] = c[2] = v > 0.5f ? 0.8f : 0.2f;
            if (fabsf(u - 0.5f) < 0.01f && fabsf(v - 0.8f) < 0.02f) c[0] = 200.0f, c[1] = 180.0f, c[2] = 150.0f;
        }
    world_preview_fit_map(map, &fit);
    vec3 d = fit.lobe_count ? v3(fit.lobe_dir[0][0], fit.lobe_dir[0][1], fit.lobe_dir[0][2]) : v3(0, 0, 0);
    vec3 want = v3(cosf(0.3f * (float)TL_PI), 0.0f, sinf(0.3f * (float)TL_PI));
    CHECK(fit.lobe_count >= 1 && v3_dot(d, want) > 0.99f && fit.sky[0] > fit.ground[0], "um sol vira um lobo na direção dele (%.3f)",
          v3_dot(d, want));
    free(map);
    // the scene's World through the shader: the HDRI's sun found
    static Scene s;
    empty_scene(&s);
    world_env(&s, ENV_EQUIRECTANGULAR);
    const StudioHdri* h = world_preview_hdri(&s);
    vec3 sun = v3(cosf((float)TL_PI * 0.3f) * cosf((float)TL_PI * (1.0f - 0.6f)), cosf((float)TL_PI * 0.3f) * sinf((float)TL_PI * (1.0f - 0.6f)), sinf((float)TL_PI * 0.3f));
    float best = -1.0f;
    for (int i = 0; h && i < h->lobe_count; i++) best = fmaxf(best, v3_dot(v3(h->lobe_dir[i][0], h->lobe_dir[i][1], h->lobe_dir[i][2]), sun));
    CHECK(h && best > 0.99f, "o HDRI da cena: um lobo no sol (%.3f)", best);
    scene_clear(&s);
    // a volume material: its extinction, albedo and emission at a point
    empty_scene(&s);
    int m = mat_new(&s, "Névoa");
    NodeTree* t = s.materials[m].tree;
    int pv = nadd(t, NODE_PRINCIPLED_VOLUME), o = nadd(t, NODE_OUTPUT_MATERIAL);
    nlink(t, pv, 0, o, 1);
    t->nodes[pv].in[1][0] = 2.0f;               // density
    nset(t, pv, 0, 0.6f, 0.4f, 0.2f);           // color
    t->nodes[pv].in[4][0] = 3.0f;               // emission strength
    nset(t, pv, 5, 1.0f, 0.5f, 0.25f);          // emission color
    CHECK(material_volume_only(&s.materials[m]) && material_has_volume(&s.materials[m]), "material só de volume");
    RenderShaderEval* e = render_shader_eval_new(t, RSE_MATERIAL, -1, -1, mat4_identity(), v3(-1, -1, -1), v3(1, 1, 1));
    float v[7] = { 0 };
    if (e) render_shader_eval_volume(e, v3(0.1f, 0.2f, 0.3f), v);
    CHECK(e && render_shader_eval_has_volume(e) && fabsf(v[0] - 2.0f) < 1e-3f && fabsf(v[1] - 0.6f) < 1e-3f && fabsf(v[3] - 0.2f) < 1e-3f &&
              fabsf(v[4] - 3.0f) < 1e-2f && fabsf(v[6] - 0.75f) < 1e-2f,
          "Volume Principled: extinção %.3f, albedo %.3f %.3f %.3f, emissão %.3f %.3f %.3f", v[0], v[1], v[2], v[3], v[4], v[5], v[6]);
    render_shader_eval_free(e);
    int cube = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0));
    object_set_material(&s.objects[cube], m);
    CHECK(object_volume_only(&s, &s.objects[cube]) && object_volume_material(&s, &s.objects[cube]) == m,
          "o cubo só de volume (a Prévia do material o percorre em vez de desenhar as faces)");
    scene_clear(&s);
}

// --- Hair (and volume objects) have material slots: the Shader Editor and the Material tab edit them ---

static void test_world_hair_slots(void) {
    printf("world: hair e volumes com slots de material (Editor de shader)\n");
    static Scene s;
    empty_scene(&s);
    int head = scene_add_primitive(&s, PRIM_UV_SPHERE, v3(0, 0, 0));
    int hair = scene_add_hair(&s, head, 0);
    int m = scene_add_material(&s, "Cabelo");
    bool ok = hair >= 0 && object_has_material_slots(&s.objects[hair]);
    if (ok) object_set_material(&s.objects[hair], m);
    CHECK(ok && object_active_material(&s, &s.objects[hair]) == m, "o hair tem slots e o material ativo (era -1: o Editor de shader não o mostrava)");
    int vo = scene_add_volume_object(&s, 0, "", v3(0, 0, 0), v3(1, 1, 1));
    ok = vo >= 0 && object_has_material_slots(&s.objects[vo]);
    if (ok) object_set_material(&s.objects[vo], m);
    CHECK(ok && object_active_material(&s, &s.objects[vo]) == m, "objetos Volume também");
    scene_clear(&s);
}

// Every node type alone: its preview renders (no crash) on the sphere and on the plane.
static void test_world_preview_sweep(void) {
    printf("world: prévia de cada tipo de node, sozinho\n");
    const NodeDef* list[NODE_TYPE_COUNT];
    int n = node_def_list(list, NODE_TYPE_COUNT), made = 0;
    static uint8_t px[32 * 32 * 4];
    bool verbose = getenv("TLENDER_WORLD_VERBOSE") != NULL;
    for (int i = 0; i < n; i++) {
        static NodeTree t;
        memset(&t, 0, sizeof t);
        int nd = nadd(&t, list[i]->type);
        if (nd < 0) continue;
        for (int shape = 0; shape < 2; shape++) {
            if (verbose) printf("  %s %d\n", list[i]->idname, shape), fflush(stdout);
            made += node_preview_render(&t, nd, shape, 32, px);
        }
    }
    CHECK(made > 0, "%d tipos, %d prévias feitas", n, made);
}

static void world_env_path_init(void) {
    snprintf(g_env_path, sizeof g_env_path, "%s/tests/data/world/env.hdr", TLENDER_SOURCE_DIR);
}

static void test_world_all(void) {
    world_env_path_init();
    test_world_defs();
    test_world_hdr_files();
    test_world_files();
    test_world_previews();
    test_world_preview_sweep();
    test_world_preview_fit();
    test_world_hair_slots();
}

static void test_world_gpu(void) {
    world_env_path_init();
    test_world_cycles();
    test_world_sampling();
}

static int test_world_main(void) {
    test_world_all();
    char err[256] = "";
    g_gpu_ok = test_gpu_device(err, sizeof err);
    if (!g_gpu_ok) printf("  (sem GPU: %s)\n", err);
    test_world_gpu();
    if (g_gpu_ok) {
        gpu_device_destroy(&g_gpu);
        g_gpu_ok = false;
    }
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}

// A scene for the app (tlender_tests world-scene <file>): the HDRI world, a glossy sphere, a cube of noise fog (a
// volume-only material), a head with hair and its own hair material.
static int world_scene(const char* path) {
    world_env_path_init();
    static Scene s;
    scene_init_default(&s);
    world_env(&s, ENV_EQUIRECTANGULAR);
    snprintf(s.world.name, sizeof s.world.name, "HDRI");
    int sp = scene_add_primitive(&s, PRIM_UV_SPHERE, v3(2.5f, 0, 1));
    int m = mat_new(&s, "Metal");
    NodeTree* t = s.materials[m].tree;
    nodetree_default_material(t);
    int p = nodetree_surface_principled(t);
    t->nodes[p].in[1][0] = 1.0f, t->nodes[p].in[2][0] = 0.15f;
    object_set_material(&s.objects[sp], m);
    int fog = scene_add_primitive(&s, PRIM_CUBE, v3(-2.5f, 0, 1));
    m = mat_new(&s, "Névoa");
    t = s.materials[m].tree;
    int tc = nadd(t, NODE_TEX_COORD), nz = nadd(t, NODE_TEX_NOISE), pv = nadd(t, NODE_PRINCIPLED_VOLUME), o = nadd(t, NODE_OUTPUT_MATERIAL);
    t->nodes[tc].x = -700, t->nodes[nz].x = -480, t->nodes[pv].x = -220, t->nodes[o].x = 60;
    nlink(t, tc, 3, nz, 0);
    nlink(t, nz, 0, pv, 1);
    nlink(t, pv, 0, o, 1);
    t->nodes[nz].in[2][0] = 2.0f;
    nset(t, pv, 0, 0.9f, 0.5f, 0.2f);
    object_set_material(&s.objects[fog], m);
    int head = scene_add_primitive(&s, PRIM_UV_SPHERE, v3(0, 3, 1));
    int hair = scene_add_hair(&s, head, 0);
    if (hair >= 0) {
        m = mat_new(&s, "Cabelo");
        t = s.materials[m].tree;
        int hb = nadd(t, NODE_BSDF_HAIR_PRINCIPLED), ho = nadd(t, NODE_OUTPUT_MATERIAL);
        t->nodes[hb].x = -340;
        nlink(t, hb, 0, ho, 0);
        object_set_material(&s.objects[hair], m);
    }
    scene_evaluate(&s, -1);
    static View3D view;
    view3d_init(&view);
    char err[256] = "";
    bool ok = scene_save_file(&s, &view, path, err, sizeof err);
    printf(ok ? "cena gravada: %s\n" : "erro: %s\n", ok ? path : err);
    scene_clear(&s);
    return ok ? 0 : 1;
}
