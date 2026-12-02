// Shading tests: node trees, the node compiler (SVM), textures, Principled layers, volumes, emissive
// meshes, CPU x GPU parity with node programs and the v5 file format. Included by test_core.c
// (shares CHECK, wait_render, add_camera and the GPU device).
#include "nodes.h"
#include "svm_compile.h"
#include "sky.h"
#include "kernel/kernel_sky_types.h"

static int mat_new(Scene* s, const char* name) {
    int m = scene_add_material(s, name);
    nodetree_init(s->materials[m].tree);
    return m;
}

static int nadd(NodeTree* t, int type) { return nodetree_add_node(t, type, 0.0f, 0.0f); }

static void nset(NodeTree* t, int n, int in, float a, float b, float c) {
    t->nodes[n].in[in][0] = a;
    t->nodes[n].in[in][1] = b;
    t->nodes[n].in[in][2] = c;
}

static void nlink(NodeTree* t, int a, int as, int b, int bs) {
    if (!nodetree_link(t, a, as, b, bs)) printf("  (aviso: ligação %d.%d -> %d.%d recusada)\n", a, as, b, bs);
}

// Orthographic camera looking down -Z from pos, covering [-half, half] around it.
static RenderCamera cam_down(vec3 pos, float half, int w, int h) {
    RenderCamera c;
    memset(&c, 0, sizeof c);
    c.pos = pos;
    c.fwd = v3(0, 0, -1);
    c.up = v3(0, 1, 0);
    c.right = v3(1, 0, 0);
    c.half_w = half;
    c.half_h = half * (float)h / (float)w;
    c.ortho = true;
    c.width = w;
    c.height = h;
    return c;
}

static float* cpu_image(Scene* s, const RenderCamera* cam, int spp) {
    char err[256] = "";
    RenderJob* job = render_start_ex(s, cam, spp, 0, err, sizeof err);
    CHECK(job != NULL, "render CPU iniciou: %s", err);
    if (!job) return NULL;
    RenderStatus st;
    wait_render(job, &st);
    float* img = malloc(sizeof(float) * 3 * (size_t)cam->width * cam->height);
    render_read(job, img, NULL, NULL);
    render_free(job);
    return img;
}

static float* gpu_image(Scene* s, const RenderCamera* cam, int spp, double* seconds) {
    if (!g_gpu_ok) return NULL;
    char err[256] = "";
    double t0 = tl_time_seconds();
    GpuRenderJob* job = gpu_render_start_ex(&g_gpu, s, cam, spp, err, sizeof err);
    CHECK(job != NULL, "render GPU iniciou: %s", err);
    if (!job) return NULL;
    gpu_render_wait(job);
    if (seconds) *seconds = tl_time_seconds() - t0;
    float* img = malloc(sizeof(float) * 3 * (size_t)cam->width * cam->height);
    gpu_render_read(job, img, NULL, NULL);
    gpu_render_free(job);
    return img;
}

static void region_mean(const float* img, int w, int x0, int y0, int x1, int y1, float out[3]) {
    double s[3] = { 0, 0, 0 };
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++)
            for (int k = 0; k < 3; k++) s[k] += img[((size_t)y * w + x) * 3 + k];
    for (int k = 0; k < 3; k++) out[k] = (float)(s[k] / ((double)(x1 - x0) * (y1 - y0)));
}

static float image_mean(const float* img, int w, int h) {
    float m[3];
    region_mean(img, w, 0, 0, w, h, m);
    return (m[0] + m[1] + m[2]) / 3.0f;
}

// A scene with only what a test adds, black World and Blender's bounce limits.
static void empty_scene(Scene* s) {
    scene_init_empty(s);
    s->render.world_color[0] = s->render.world_color[1] = s->render.world_color[2] = 0.0f;
    // the 1 px box of the Ray Tracing before the pixel filter setting (the references of these tests use it)
    s->render.filter_type = PIXEL_FILTER_BOX;
    s->render.filter_width = 1.0f;
}

// Both renderers on the same scene: each mean must be within tol of expected.
static void check_both(Scene* s, const RenderCamera* cam, int spp, float expected, float tol, const char* what) {
    float* a = cpu_image(s, cam, spp);
    float* b = gpu_image(s, cam, spp, NULL);
    float ma = a ? image_mean(a, cam->width, cam->height) : -1.0f, mb = b ? image_mean(b, cam->width, cam->height) : -1.0f;
    printf("  %s: CPU %.4f, GPU %.4f, esperado %.4f\n", what, ma, mb, expected);
    if (a) CHECK(fabsf(ma - expected) <= tol * fmaxf(expected, 1e-3f), "%s (CPU)", what);
    if (b) CHECK(fabsf(mb - expected) <= tol * fmaxf(expected, 1e-3f), "%s (GPU)", what);
    free(a);
    free(b);
}

static void test_node_trees(void) {
    printf("nodes: árvore, ligações e definições\n");
    static const struct { int type, nin, nout; } sizes[] = {
        { NODE_OUTPUT_MATERIAL, NIN_OUTPUT_MATERIAL, 0 }, { NODE_BSDF_PRINCIPLED, NIN_BSDF_PRINCIPLED, 1 },
        { NODE_BSDF_DIFFUSE, NIN_BSDF_DIFFUSE, 1 },       { NODE_BSDF_GLOSSY, NIN_BSDF_GLOSSY, 1 },
        { NODE_BSDF_GLASS, NIN_BSDF_GLASS, 1 },           { NODE_BSDF_TRANSLUCENT, NIN_BSDF_TRANSLUCENT, 1 },
        { NODE_BSDF_TRANSPARENT, NIN_BSDF_TRANSPARENT, 1 }, { NODE_BSDF_SHEEN, NIN_BSDF_SHEEN, 1 },
        { NODE_SUBSURFACE_SCATTERING, NIN_SUBSURFACE_SCATTERING, 1 },
        { NODE_EMISSION, NIN_EMISSION, 1 },               { NODE_MIX_SHADER, NIN_MIX_SHADER, 1 },
        { NODE_ADD_SHADER, NIN_ADD_SHADER, 1 },           { NODE_PRINCIPLED_VOLUME, NIN_PRINCIPLED_VOLUME, 1 },
        { NODE_VOLUME_ABSORPTION, NIN_VOLUME_ABSORPTION, 1 }, { NODE_VOLUME_SCATTER, NIN_VOLUME_SCATTER, 1 },
        { NODE_TEX_IMAGE, NIN_TEX_IMAGE, NOUT_TEX_IMAGE },
        { NODE_TEX_COORD, 0, NOUT_TEX_COORD },            { NODE_GEOMETRY, 0, NOUT_GEOMETRY + 1 }, // +1: Pointiness, lowered apart
        { NODE_OBJECT_INFO, 0, NOUT_OBJECT_INFO },        { NODE_FRESNEL, NIN_FRESNEL, 1 },
        { NODE_LAYER_WEIGHT, NIN_LAYER_WEIGHT, NOUT_LAYER_WEIGHT }, { NODE_LIGHT_PATH, 0, NOUT_LIGHT_PATH },
        { NODE_TEX_NOISE, NIN_TEX_NOISE, NOUT_TEX_NOISE }, { NODE_TEX_VORONOI, NIN_TEX_VORONOI, NOUT_TEX_VORONOI },
        { NODE_TEX_CHECKER, NIN_TEX_CHECKER, NOUT_TEX_CHECKER }, { NODE_TEX_GRADIENT, NIN_TEX_GRADIENT, NOUT_TEX_GRADIENT },
        { NODE_TEX_WAVE, NIN_TEX_WAVE, NOUT_TEX_WAVE },   { NODE_TEX_WHITE_NOISE, NIN_TEX_WHITE_NOISE, NOUT_TEX_WHITE_NOISE },
        { NODE_MIX, NIN_MIX, NOUT_MIX },                  { NODE_INVERT, NIN_INVERT, 1 },
        { NODE_HUE_SAT, NIN_HUE_SAT, 1 },                 { NODE_BRIGHT_CONTRAST, NIN_BRIGHT_CONTRAST, 1 },
        { NODE_GAMMA, NIN_GAMMA, 1 },                     { NODE_COLOR_RAMP, 1, NOUT_COLOR_RAMP },
        { NODE_MATH, NIN_MATH, 1 },                       { NODE_VECTOR_MATH, NIN_VECTOR_MATH, NOUT_VECTOR_MATH },
        { NODE_MAP_RANGE, NIN_MAP_RANGE, 1 },             { NODE_CLAMP, NIN_CLAMP, 1 },
        { NODE_SEPARATE_XYZ, 1, NOUT_SEPARATE },          { NODE_COMBINE_XYZ, NIN_COMBINE, 1 },
        { NODE_SEPARATE_COLOR, 1, NOUT_SEPARATE },        { NODE_COMBINE_COLOR, NIN_COMBINE, 1 },
        { NODE_RGB_TO_BW, 1, 1 },                         { NODE_BLACKBODY, 1, 1 },
        { NODE_MAPPING, NIN_MAPPING, 1 },                 { NODE_BUMP, NIN_BUMP + 1, 1 }, // + Filter Width (a prop)
        { NODE_NORMAL_MAP, NIN_NORMAL_MAP, 1 },           { NODE_VECTOR_ROTATE, NIN_VECTOR_ROTATE, 1 },
        { NODE_RGB_CURVE, NIN_CURVES, 1 },                { NODE_VECTOR_CURVE, NIN_CURVES, 1 },
        { NODE_FLOAT_CURVE, NIN_CURVES, 1 },
        // Compiled into other instructions (svm_compile.c)
        { NODE_DISPLACEMENT, 4, 1 },                      { NODE_VECTOR_DISPLACEMENT, 3, 1 },
        { NODE_NORMAL, 1, 2 },                            { NODE_UV_MAP, 0, 1 },
        { NODE_ATTRIBUTE, 0, 4 },                         { NODE_COLOR_ATTRIBUTE, 0, 2 },
        { NODE_AMBIENT_OCCLUSION, 3, 2 },                 { NODE_BEVEL, 2, 1 },
        { NODE_WIREFRAME, 1, 1 },
        { NODE_BSDF_HAIR_PRINCIPLED, NIN_BSDF_HAIR_PRINCIPLED, 1 }, { NODE_BSDF_HAIR, NIN_BSDF_HAIR, 1 },
        { NODE_BSDF_HAIR_TOON, NIN_BSDF_HAIR_TOON, 1 },  { NODE_HAIR_INFO, 0, NOUT_HAIR_INFO },
        { NODE_PARTICLE_INFO, 0, NOUT_PARTICLE_INFO },
        { NODE_VOLUME_FIRE, NIN_VOLUME_FIRE, 1 },         { NODE_VOLUME_SMOKE, NIN_VOLUME_FIRE, 1 },
        { NODE_VOLUME_EXPLOSION, NIN_VOLUME_FIRE, 1 },    { NODE_VOLUME_INFO, 0, 4 },
        // Simulation materials (nodes_sim.inc): textures with their instruction, the rest compiled into others
        { NODE_TEX_BRICK, NIN_TEX_BRICK, NOUT_TEX_BRICK }, { NODE_TEX_MAGIC, NIN_TEX_MAGIC, NOUT_TEX_MAGIC },
        { NODE_TEX_WEAVE, NIN_TEX_WEAVE, NOUT_TEX_WEAVE }, { NODE_TEX_OCEAN, NIN_TEX_OCEAN, NOUT_TEX_OCEAN },
        { NODE_TEX_FIBERS, NIN_TEX_FIBERS, NOUT_TEX_FIBERS }, { NODE_TEX_CRACKS, 7, 4 },
        { NODE_TEX_STONES, 6, 4 },                        { NODE_TEX_GRAINS, 4, 4 },
        { NODE_SIM_WATER, 13, 2 },                        { NODE_SIM_WATER_TOON, 10, 1 },
        { NODE_SIM_FABRIC, 8, 1 },                        { NODE_SIM_SOIL, 11, 1 },
        { NODE_SIM_MUD, 10, 1 },                          { NODE_SIM_SAND, 11, 1 },
        { NODE_SIM_SNOW, 10, 1 },                         { NODE_SIM_ICE, 9, 1 },
        { NODE_SIM_ROCK, 10, 1 },                         { NODE_SIM_BARK, 9, 1 },
        { NODE_SIM_LEAF, 8, 1 },                          { NODE_SIM_LAVA, 10, 1 },
        { NODE_SIM_WETNESS, 4, 3 },
        // World (world.c)
        { NODE_OUTPUT_WORLD, 2, 0 },                      { NODE_BACKGROUND, 2, 1 },
        { NODE_TEX_ENVIRONMENT, NIN_TEX_ENVIRONMENT, NOUT_TEX_ENVIRONMENT },
        // Wet and burnt layers (nodes_layer.inc)
        { NODE_LAYER_WET, 11, 1 },                        { NODE_LAYER_BURN, 12, 1 },
        { NODE_BURN_INFO, 0, 5 },
        // Sky and rain (nodes_sky.inc)
        { NODE_TEX_SKY, TSKY_COUNT, NOUT_TEX_SKY },       { NODE_SKY, SKYIN_COUNT, NOUT_TEX_SKY },
        { NODE_RAIN_INFO, NIN_RAIN_INFO, NOUT_RAIN_INFO }, { NODE_WET_SURFACE, NIN_WET_SURFACE, NOUT_WET_SURFACE },
        { NODE_TEX_RAIN_RIPPLES, NIN_TEX_RAIN_RIPPLES, NOUT_TEX_RAIN_RIPPLES },
        { NODE_TEX_RAIN_DROPS, NIN_TEX_RAIN_DROPS, NOUT_TEX_RAIN_DROPS }, // wave 0.10
        { NODE_WET_SHADER, NIN_WET_SHADER, NOUT_WET_SHADER }, { NODE_SNOW_SHADER, NIN_SNOW_SHADER, NOUT_SNOW_SHADER }, // wave 0.11
        // the shading engine wave (2026-11-14)
        { NODE_BSDF_TOON, NIN_BSDF_TOON, 1 },             { NODE_BSDF_METALLIC, NIN_BSDF_METALLIC, 1 },
        { NODE_BSDF_REFRACTION, NIN_BSDF_REFRACTION, 1 }, { NODE_LAYER_SHADER, NIN_LAYER_SHADER, 1 },
    };
    int bad = 0, n = (int)(sizeof sizes / sizeof sizes[0]);
    for (int i = 0; i < n; i++) {
        const NodeDef* d = node_def(sizes[i].type);
        if (!d || d->nin != sizes[i].nin || d->nout != sizes[i].nout) {
            bad++;
            printf("  tipo %d: %d/%d, kernel espera %d/%d\n", sizes[i].type, d ? d->nin : -1, d ? d->nout : -1,
                   sizes[i].nin, sizes[i].nout);
        }
    }
    const NodeDef* list[NODE_TYPE_COUNT];
    CHECK(bad == 0 && node_def_list(list, NODE_TYPE_COUNT) == n + 2, "soquetes dos %d tipos batem com o kernel (+ RGB e Valor)", n);
    CHECK(node_def_by_idname("ShaderNodeBsdfPrincipled")->type == NODE_BSDF_PRINCIPLED, "busca por idname do Blender");

    static NodeTree t;
    nodetree_default_material(&t);
    int p = nodetree_surface_principled(&t), o = nodetree_output_node(&t);
    CHECK(t.node_count == 2 && t.link_count == 1 && p >= 0 && o >= 0, "material novo: Principled -> Saída");
    int mix = nadd(&t, NODE_MIX_SHADER);
    CHECK(!nodetree_link(&t, p, 0, mix, 0), "shader não liga em entrada de valor");
    int a = nadd(&t, NODE_MATH), b = nadd(&t, NODE_MATH);
    CHECK(nodetree_link(&t, a, 0, b, 0) && !nodetree_link(&t, b, 0, a, 1), "ciclo recusado");
    CHECK(nodetree_link(&t, a, 0, b, 0) && t.link_count == 2, "religar a mesma entrada substitui a ligação");
    int tc = nadd(&t, NODE_TEX_COORD), noise = nadd(&t, NODE_TEX_NOISE);
    nlink(&t, tc, 0, noise, 0);
    nlink(&t, noise, 1, p, 0);
    nodetree_remove_node(&t, noise);
    bool links_ok = true;
    for (int i = 0; i < t.link_count; i++)
        if (t.links[i].from >= t.node_count || t.links[i].to >= t.node_count) links_ok = false;
    CHECK(t.node_count == 6 && t.link_count == 2 && links_ok, "remover node remove suas ligações (%d ligações)", t.link_count);

    // Compiler: constant fast path, programs, flags.
    SvmCompiled c;
    nodetree_default_material(&t);
    svm_compile_material(&t, &c, false);
    int flags;
    memcpy(&flags, &c.kmat[KMAT_FLAGS], sizeof flags);
    CHECK(c.ok && c.surface_entry < 0 && svm_compiled_size(&c) == 0 &&
              flags == (KMAT_FLAG_SURFACE | KMAT_FLAG_MULTISCATTER),
          "Principled simples vira constantes (flags %d)", flags);
    svm_compiled_free(&c);
    svm_compile_material(&t, &c, true);
    CHECK(c.ok && c.surface_entry == 0 && svm_compiled_size(&c) > NIN_BSDF_PRINCIPLED, "forçado: programa de %d palavras",
          svm_compiled_size(&c));
    svm_compiled_free(&c);
    p = nodetree_surface_principled(&t);
    tc = nadd(&t, NODE_TEX_COORD);
    noise = nadd(&t, NODE_TEX_NOISE);
    nlink(&t, tc, 0, noise, 0);
    nlink(&t, noise, 0, p, 2);
    svm_compile_material(&t, &c, false);
    CHECK(c.ok && c.surface_entry >= 0, "textura na rugosidade: programa");
    svm_compiled_free(&c);
    nodetree_init(&t);
    nadd(&t, NODE_OUTPUT_MATERIAL);
    svm_compile_material(&t, &c, false);
    memcpy(&flags, &c.kmat[KMAT_FLAGS], sizeof flags);
    CHECK(flags & KMAT_FLAG_BLACK, "saída sem nada: superfície preta");
    svm_compiled_free(&c);
    int vol = nadd(&t, NODE_PRINCIPLED_VOLUME);
    nlink(&t, vol, 0, 0, 1);
    svm_compile_material(&t, &c, false);
    memcpy(&flags, &c.kmat[KMAT_FLAGS], sizeof flags);
    CHECK((flags & KMAT_FLAG_VOLUME) && (flags & KMAT_FLAG_SHADOW_PASS) && !(flags & KMAT_FLAG_SURFACE) &&
              !(flags & KMAT_FLAG_VOLUME_HETERO) && c.volume_entry < 0,
          "só volume: superfície invisível, volume constante");
    svm_compiled_free(&c);
    noise = nadd(&t, NODE_TEX_NOISE);
    nlink(&t, noise, 0, vol, 1);
    svm_compile_material(&t, &c, false);
    memcpy(&flags, &c.kmat[KMAT_FLAGS], sizeof flags);
    CHECK((flags & KMAT_FLAG_VOLUME_HETERO) && c.volume_entry >= 0, "densidade com textura: volume heterogêneo");
    svm_compiled_free(&c);
}

static void test_svm_matches_constants(void) {
    printf("nodes: programa SVM = constantes (Principled com revestimento e aveludado)\n");
    static Scene s;
    empty_scene(&s);
    int sp = scene_add_primitive(&s, PRIM_UV_SPHERE, v3(0, 0, 0));
    mesh_set_smooth(&s.meshes[s.objects[sp].mesh], true);
    int m = scene_add_material(&s, "Mat");
    NodeTree* t = s.materials[m].tree;
    int p = nodetree_surface_principled(t);
    nset(t, p, 0, 0.7f, 0.3f, 0.2f);
    t->nodes[p].in[1][0] = 0.5f;  // metallic
    t->nodes[p].in[2][0] = 0.3f;  // roughness
    t->nodes[p].in[18][0] = 0.6f; // coat
    nset(t, p, 21, 0.9f, 0.8f, 0.6f);
    t->nodes[p].in[23][0] = 0.4f; // sheen
    object_set_material(&s.objects[sp], m);
    int li = scene_add_light(&s, v3(3, -2, 4));
    s.objects[li].light_power_w = 800.0f;
    s.render.world_color[0] = s.render.world_color[1] = s.render.world_color[2] = 0.2f;
    RenderCamera cam = cam_down(v3(0, 0, 5), 1.1f, 32, 32);
    float* a = cpu_image(&s, &cam, 16);
    render_force_svm = true;
    float* b = cpu_image(&s, &cam, 16);
    render_force_svm = false;
    if (a && b) {
        double diff = 0, sum = 0;
        for (int i = 0; i < 32 * 32 * 3; i++) {
            diff += fabs(a[i] - b[i]);
            sum += a[i];
        }
        CHECK(sum > 0 && diff / sum < 1e-4, "diferença relativa %.2e", diff / sum);
    }
    free(a);
    free(b);
    scene_clear(&s);
}

static void test_checker_emission(void) {
    printf("nodes: xadrez -> emissão (coordenadas geradas)\n");
    static Scene s;
    empty_scene(&s);
    int pl = scene_add_primitive(&s, PRIM_PLANE, v3(0, 0, 0));
    int m = mat_new(&s, "Xadrez");
    NodeTree* t = s.materials[m].tree;
    int o = nadd(t, NODE_OUTPUT_MATERIAL), em = nadd(t, NODE_EMISSION), ck = nadd(t, NODE_TEX_CHECKER);
    t->nodes[ck].in[3][0] = 2.0f; // scale: 2 x 2 cells on the plane
    nlink(t, ck, 0, em, 0);
    nlink(t, em, 0, o, 0);
    object_set_material(&s.objects[pl], m);
    RenderCamera cam = cam_down(v3(0, 0, 5), 1.0f, 32, 32);
    for (int dev = 0; dev < 2; dev++) {
        float* img = dev == 0 ? cpu_image(&s, &cam, 4) : gpu_image(&s, &cam, 4, NULL);
        if (!img) continue;
        float ul[3], ur[3], ll[3], lr[3];
        region_mean(img, 32, 2, 2, 14, 14, ul);
        region_mean(img, 32, 18, 2, 30, 14, ur);
        region_mean(img, 32, 2, 18, 14, 30, ll);
        region_mean(img, 32, 18, 18, 30, 30, lr);
        CHECK(fabsf(ul[0] - 0.8f) < 1e-3f && fabsf(lr[0] - 0.8f) < 1e-3f && fabsf(ur[0] - 0.2f) < 1e-3f &&
                  fabsf(ll[0] - 0.2f) < 1e-3f,
              "%s: quadrantes %.3f %.3f / %.3f %.3f", dev ? "GPU" : "CPU", ul[0], ur[0], ll[0], lr[0]);
        free(img);
    }
    scene_clear(&s);
}

// Volume-only cube in front of an emitting plane, seen along Z through 2 m of medium.
static int volume_cube_scene(Scene* s, float back_emission) {
    empty_scene(s);
    if (back_emission > 0.0f) {
        int bp = scene_add_primitive(s, PRIM_PLANE, v3(0, 0, -3));
        s->objects[bp].scale = v3(10, 10, 1);
        int bm = mat_new(s, "Fundo");
        NodeTree* bt = s->materials[bm].tree;
        int o = nadd(bt, NODE_OUTPUT_MATERIAL), em = nadd(bt, NODE_EMISSION);
        bt->nodes[em].in[1][0] = back_emission;
        nlink(bt, em, 0, o, 0);
        object_set_material(&s->objects[bp], bm);
    }
    int cube = scene_add_primitive(s, PRIM_CUBE, v3(0, 0, 0));
    int m = mat_new(s, "Volume");
    nadd(s->materials[m].tree, NODE_OUTPUT_MATERIAL);
    object_set_material(&s->objects[cube], m);
    return m;
}

static void test_volumes(void) {
    printf("volumes: absorção, emissão, ray marching, teste do forno\n");
    static Scene s;
    RenderCamera cam = cam_down(v3(0, 0, 5), 0.6f, 16, 16);

    int m = volume_cube_scene(&s, 1.0f);
    NodeTree* t = s.materials[m].tree;
    int ab = nadd(t, NODE_VOLUME_ABSORPTION);
    nset(t, ab, 0, 0.0f, 0.0f, 0.0f);
    t->nodes[ab].in[1][0] = 0.5f;
    nlink(t, ab, 0, 0, 1);
    check_both(&s, &cam, 8, expf(-1.0f), 0.01f, "absorção, 2 m a densidade 0,5");

    // The same density through nodes that read the position: ray marched, same result.
    int tc = nadd(t, NODE_TEX_COORD), sep = nadd(t, NODE_SEPARATE_XYZ), mul = nadd(t, NODE_MATH), add = nadd(t, NODE_MATH);
    t->nodes[mul].prop[0] = MATH_MULTIPLY;
    t->nodes[mul].in[1][0] = 0.0f;
    t->nodes[add].prop[0] = MATH_ADD;
    t->nodes[add].in[1][0] = 0.5f;
    nlink(t, tc, 0, sep, 0);
    nlink(t, sep, 0, mul, 0);
    nlink(t, mul, 0, add, 0);
    nlink(t, add, 0, ab, 1);
    check_both(&s, &cam, 8, expf(-1.0f), 0.01f, "absorção por ray marching");
    scene_clear(&s);

    m = volume_cube_scene(&s, 0.0f);
    t = s.materials[m].tree;
    int em = nadd(t, NODE_EMISSION);
    t->nodes[em].in[1][0] = 0.5f;
    nlink(t, em, 0, 0, 1);
    check_both(&s, &cam, 8, 1.0f, 0.01f, "emissão de volume, 2 m a 0,5");
    scene_clear(&s);

    // White furnace: a scattering-only medium under a uniform World keeps radiance 1.
    empty_scene(&s);
    s.render.world_color[0] = s.render.world_color[1] = s.render.world_color[2] = 1.0f;
    s.render.max_bounces = s.render.volume_bounces = s.render.transparent_bounces = 256;
    int sp = scene_add_primitive(&s, PRIM_ICO_SPHERE, v3(0, 0, 0));
    m = mat_new(&s, "Névoa");
    t = s.materials[m].tree;
    int o = nadd(t, NODE_OUTPUT_MATERIAL), sc = nadd(t, NODE_VOLUME_SCATTER);
    nset(t, sc, 0, 1.0f, 1.0f, 1.0f);
    t->nodes[sc].in[1][0] = 3.0f;
    t->nodes[sc].in[2][0] = 0.4f;
    nlink(t, sc, 0, o, 1);
    object_set_material(&s.objects[sp], m);
    RenderCamera c2 = cam_down(v3(0, 0, 5), 0.8f, 24, 24);
    check_both(&s, &c2, 128, 1.0f, 0.02f, "forno com volume espalhador");
    scene_clear(&s);
}

// Smoke made like in Blender: Noise Texture -> Color Ramp -> Density of a Principled Volume, the
// surface left as the default Principled BSDF or removed. Every value output of every node type into
// the density must compile and render on both devices.
static void test_volume_node_density(void) {
    printf("volume: Noise -> Color Ramp -> Density e todos os nodes na densidade\n");
    static Scene s;
    RenderCamera cam = cam_down(v3(0, 0, 5), 0.8f, 24, 24);
    for (int surface = 0; surface < 2; surface++) {
        empty_scene(&s);
        s.render.world_color[0] = s.render.world_color[1] = s.render.world_color[2] = 0.5f;
        int cube = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0));
        int m = surface ? scene_add_material(&s, "Fumaça") : mat_new(&s, "Fumaça");
        NodeTree* t = s.materials[m].tree;
        int o = surface ? nodetree_output_node(t) : nadd(t, NODE_OUTPUT_MATERIAL);
        int pv = nadd(t, NODE_PRINCIPLED_VOLUME), noise = nadd(t, NODE_TEX_NOISE), ramp = nadd(t, NODE_COLOR_RAMP);
        t->nodes[noise].in[2][0] = 3.0f;
        t->nodes[ramp].ramp[0][0] = 0.4f;
        t->nodes[ramp].ramp[1][0] = 0.6f;
        nlink(t, noise, 0, ramp, 0);
        nlink(t, ramp, 0, pv, 1);
        nlink(t, pv, 0, o, 1);
        object_set_material(&s.objects[cube], m);
        float* a = cpu_image(&s, &cam, 16);
        double gs = 0;
        float* b = gpu_image(&s, &cam, 16, &gs);
        printf("  GPU %.1f s\n", gs);
        float ma = a ? image_mean(a, cam.width, cam.height) : -1.0f, mb = b ? image_mean(b, cam.width, cam.height) : ma;
        printf("  %s: CPU %.4f, GPU %.4f\n", surface ? "com superfície" : "só volume", ma, mb);
        CHECK(isfinite(ma) && ma > 0.0f && ma < 1.0f, "fumaça com rampa (CPU) %f", ma);
        CHECK(isfinite(mb) && fabsf(ma - mb) < 0.05f * ma + 0.01f, "fumaça com rampa CPU %f x GPU %f", ma, mb);
        free(a);
        free(b);
        scene_clear(&s);
    }
    // Every node type with a value output feeding the density (CPU: compile and run without crashing).
    const NodeDef* defs[NODE_TYPE_COUNT];
    int nd = node_def_list(defs, NODE_TYPE_COUNT), bad = 0;
    for (int i = 0; i < nd; i++)
        for (int so = 0; so < defs[i]->nout; so++) {
            if (defs[i]->out[so].type == SOCK_SHADER) continue;
            empty_scene(&s);
            int cube = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0));
            int m = mat_new(&s, "V");
            NodeTree* t = s.materials[m].tree;
            int o = nadd(t, NODE_OUTPUT_MATERIAL), pv = nadd(t, NODE_PRINCIPLED_VOLUME), src = nadd(t, defs[i]->type);
            nlink(t, pv, 0, o, 1);
            if (!nodetree_link(t, src, so, pv, 1)) continue;
            object_set_material(&s.objects[cube], m);
            RenderCamera c = cam_down(v3(0, 0, 5), 0.8f, 8, 8);
            float* a = cpu_image(&s, &c, 2);
            float ma = a ? image_mean(a, 8, 8) : NAN;
            if (!isfinite(ma)) {
                bad++;
                printf("  %s.%s -> Density: %f\n", defs[i]->idname, defs[i]->out[so].name, ma);
            }
            free(a);
            scene_clear(&s);
        }
    CHECK(bad == 0, "%d saídas de node na densidade dão imagem inválida", bad);
}

static void test_principled_layers_and_mesh_lights(void) {
    printf("Principled: conservação de energia (revestimento, aveludado, metal)\n");
    static Scene s;
    empty_scene(&s);
    s.render.world_color[0] = s.render.world_color[1] = s.render.world_color[2] = 1.0f;
    s.render.max_bounces = s.render.diffuse_bounces = s.render.glossy_bounces = 64;
    int sp = scene_add_primitive(&s, PRIM_UV_SPHERE, v3(0, 0, 0));
    mesh_set_smooth(&s.meshes[s.objects[sp].mesh], true);
    int m = scene_add_material(&s, "Branco");
    NodeTree* t = s.materials[m].tree;
    int p = nodetree_surface_principled(t);
    nset(t, p, 0, 1, 1, 1);
    t->nodes[p].in[18][0] = 1.0f; // coat
    t->nodes[p].in[23][0] = 1.0f; // sheen
    object_set_material(&s.objects[sp], m);
    RenderCamera cam = cam_down(v3(0, 0, 5), 0.6f, 16, 16);
    float* img = cpu_image(&s, &cam, 256);
    if (img) {
        float mean = image_mean(img, 16, 16);
        printf("  branco com revestimento e aveludado no forno: %.4f\n", mean);
        CHECK(mean > 0.9f && mean < 1.02f, "revestimento e aveludado conservam energia");
        free(img);
    }
    t->nodes[p].in[18][0] = 0.0f;
    t->nodes[p].in[23][0] = 0.0f;
    t->nodes[p].in[1][0] = 1.0f; // metallic
    check_both(&s, &cam, 256, 1.0f, 0.03f, "metal branco rugoso no forno (multiscatter)");
    scene_clear(&s);

    printf("malhas emissivas como luzes (NEE + MIS)\n");
    empty_scene(&s);
    s.render.max_bounces = 0;
    int rp = scene_add_primitive(&s, PRIM_PLANE, v3(0, 0, 0));
    s.objects[rp].scale = v3(50, 50, 1);
    s.objects[rp].color[0] = s.objects[rp].color[1] = s.objects[rp].color[2] = 0.5f;
    int ep = scene_add_primitive(&s, PRIM_PLANE, v3(0, 0, 1));
    s.objects[ep].scale = v3(1000, 1000, 1);
    m = mat_new(&s, "Céu");
    t = s.materials[m].tree;
    int o = nadd(t, NODE_OUTPUT_MATERIAL), em = nadd(t, NODE_EMISSION);
    t->nodes[em].in[1][0] = 2.0f;
    nlink(t, em, 0, o, 0);
    object_set_material(&s.objects[ep], m);
    RenderCamera c2 = cam_down(v3(0, 0, 0.5f), 0.5f, 16, 16);
    check_both(&s, &c2, 64, 1.0f, 0.02f, "plano difuso 0,5 sob plano emissor 2");
    scene_clear(&s);
}

static void test_shading_parity(void) {
    printf("GPU x CPU: nodes, relevo, mistura de shaders e volume heterogêneo\n");
    if (!g_gpu_ok) {
        printf("  (pulado: sem GPU)\n");
        return;
    }
    static Scene s;
    empty_scene(&s);
    s.render.world_color[0] = s.render.world_color[1] = s.render.world_color[2] = 0.15f;
    s.render.volume_bounces = 2;
    int sp = scene_add_primitive(&s, PRIM_UV_SPHERE, v3(-1.2f, 0, 0));
    mesh_set_smooth(&s.meshes[s.objects[sp].mesh], true);
    int m = scene_add_material(&s, "Nodes");
    NodeTree* t = s.materials[m].tree;
    int p = nodetree_surface_principled(t), o = nodetree_output_node(t);
    int noise = nadd(t, NODE_TEX_NOISE), ramp = nadd(t, NODE_COLOR_RAMP), bump = nadd(t, NODE_BUMP);
    int glossy = nadd(t, NODE_BSDF_GLOSSY), mix = nadd(t, NODE_MIX_SHADER), lw = nadd(t, NODE_LAYER_WEIGHT);
    t->nodes[noise].in[2][0] = 8.0f;
    t->nodes[ramp].ramp[0][1] = 0.8f; // red to white
    t->nodes[ramp].ramp[0][2] = 0.1f;
    t->nodes[ramp].ramp[0][3] = 0.1f;
    t->nodes[bump].in[0][0] = 0.4f;
    t->nodes[bump].in[1][0] = 0.05f;
    nlink(t, noise, 0, ramp, 0);
    nlink(t, ramp, 0, p, 0);
    nlink(t, noise, 0, bump, 2);
    nlink(t, bump, 0, p, 5);
    nlink(t, p, 0, mix, 1);
    nlink(t, glossy, 0, mix, 2);
    nlink(t, lw, 1, mix, 0);
    nlink(t, mix, 0, o, 0);
    object_set_material(&s.objects[sp], m);
    int cube = scene_add_primitive(&s, PRIM_CUBE, v3(1.3f, 0, 0));
    int vm = mat_new(&s, "Fumaça");
    NodeTree* vt = s.materials[vm].tree;
    int vo = nadd(vt, NODE_OUTPUT_MATERIAL), pv = nadd(vt, NODE_PRINCIPLED_VOLUME), vn = nadd(vt, NODE_TEX_NOISE);
    nset(vt, pv, 0, 0.9f, 0.7f, 0.5f);
    nlink(vt, vn, 0, pv, 1);
    nlink(vt, pv, 0, vo, 1);
    object_set_material(&s.objects[cube], vm);
    int li = scene_add_light(&s, v3(0, -3, 4));
    s.objects[li].light_power_w = 1500.0f;
    s.objects[li].light_radius = 0.3f;
    RenderCamera cam = cam_down(v3(0, 0, 6), 2.6f, 64, 40);
    double gpu_s = 0;
    float* a = cpu_image(&s, &cam, 128);
    float* b = gpu_image(&s, &cam, 128, &gpu_s);
    if (a && b) {
        float ma = image_mean(a, 64, 40), mb = image_mean(b, 64, 40);
        CHECK(fabsf(ma - mb) / ma < 0.02f, "brilho médio CPU %.5f x GPU %.5f", ma, mb);
        printf("  GPU: %.2f s (inclui criar o pipeline)\n", gpu_s);
    }
    free(a);
    free(b);
    scene_clear(&s);
}

static void test_file_v5(void) {
    printf("arquivo v5: materiais, nodes, slots, UVs\n");
    static Scene a, b;
    scene_init_default(&a);
    a.render.volume_bounces = 3;
    a.render.diffuse_bounces = 7;
    a.render.volume_step = 0.05f;
    int cube = 0;
    Object* co = &a.objects[cube];
    mesh_set_smooth(&a.meshes[co->mesh], true);
    int m2 = scene_add_material(&a, "Segundo");
    a.render.world_volume = m2;
    NodeTree* t = a.materials[m2].tree;
    int p = nodetree_surface_principled(t);
    int ramp = nodetree_add_node(t, NODE_COLOR_RAMP, -400.0f, 20.0f), noise = nadd(t, NODE_TEX_NOISE);
    t->nodes[ramp].prop[0] = RAMP_CONSTANT;
    t->nodes[ramp].ramp_count = 3;
    t->nodes[ramp].ramp[2][0] = 0.5f;
    t->nodes[ramp].ramp[2][1] = 0.25f;
    node_ramp_sort(&t->nodes[ramp]);
    t->nodes[noise].in[2][0] = 13.0f;
    nlink(t, noise, 0, ramp, 0);
    nlink(t, ramp, 0, p, 0);
    object_add_slot(co);
    object_set_material(co, m2);
    Mesh* mesh = &a.meshes[co->mesh];
    mesh->face_mat[3] = 1;
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    CHECK(scene_save_file(&a, &v, "tlender_test_v5.tlend", err, sizeof err), "salvar: %s", err);
    CHECK(scene_load_file(&b, NULL, "tlender_test_v5.tlend", err, sizeof err), "abrir: %s", err);
    const Object* bo = &b.objects[cube];
    CHECK(b.material_count == 2 && strcmp(b.materials[1].name, "Segundo") == 0, "materiais (%d)", b.material_count);
    CHECK(bo->slot_count == 2 && bo->mat_slots[0] == 0 && bo->mat_slots[1] == 1 && bo->active_slot == 1 && mesh_smooth_face_count(&b.meshes[bo->mesh]) == b.meshes[bo->mesh].face_count,
          "slots e sombreamento suave");
    const Mesh* bm = &b.meshes[bo->mesh];
    CHECK(bm->face_mat[3] == 1 && bm->face_mat[2] == 0 && fabsf(bm->uv[5][0] - mesh->uv[5][0]) < 1e-6f &&
              fabsf(bm->uv[5][1] - mesh->uv[5][1]) < 1e-6f,
          "slot por face e UVs");
    const NodeTree* bt = b.materials[1].tree;
    int bramp = -1;
    for (int i = 0; i < bt->node_count; i++)
        if (bt->nodes[i].type == NODE_COLOR_RAMP) bramp = i;
    CHECK(bt->node_count == t->node_count && bt->link_count == t->link_count && bramp >= 0 &&
              bt->nodes[bramp].ramp_count == 3 && bt->nodes[bramp].prop[0] == RAMP_CONSTANT &&
              fabsf(bt->nodes[bramp].ramp[1][1] - 0.25f) < 1e-6f && fabsf(bt->nodes[bramp].x + 400.0f) < 1e-4f,
          "árvore preservada (%d nodes, %d ligações)", bt->node_count, bt->link_count);
    CHECK(b.render.volume_bounces == 3 && b.render.diffuse_bounces == 7 && fabsf(b.render.volume_step - 0.05f) < 1e-6f &&
              b.render.world_volume == 1,
          "caminhos de luz e volume do mundo");
    tl_remove_file("tlender_test_v5.tlend");
    scene_clear(&a);
    scene_clear(&b);
}

// A 2x2 PNG: gray 128, red / green, blue (top row first, as the file stores it).
static const char* const k_test_png = "tlender_test_image.png";
static void write_test_png(void) {
    static const uint8_t px[16] = { 128, 128, 128, 255, 255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255 };
    CHECK(png_write_rgba(k_test_png, px, 2, 2), "PNG de teste gravado");
}

// Plane with an Image Texture -> Emission material; returns the image node.
static int image_plane_scene(Scene* s, int* material) {
    empty_scene(s);
    int pl = scene_add_primitive(s, PRIM_PLANE, v3(0, 0, 0));
    int m = mat_new(s, "Imagem");
    NodeTree* t = s->materials[m].tree;
    int o = nadd(t, NODE_OUTPUT_MATERIAL), em = nadd(t, NODE_EMISSION), im = nadd(t, NODE_TEX_IMAGE);
    snprintf(t->nodes[im].image, sizeof t->nodes[im].image, "%s", k_test_png);
    t->nodes[im].prop[0] = IMAGE_INTERP_CLOSEST;
    nlink(t, im, 0, em, 0);
    nlink(t, em, 0, o, 0);
    object_set_material(&s->objects[pl], m);
    if (material) *material = m;
    return im;
}

static void test_image_texture(void) {
    printf("textura de imagem: PNG, UVs, sRGB e Não-cor\n");
    write_test_png();
    image_cache_reload(k_test_png);
    const TlImage* img = image_cache_get(k_test_png);
    CHECK(img && img->texels && img->width == 2 && img->height == 2, "PNG lido de volta");
    static Scene s;
    int m = 0, im = image_plane_scene(&s, &m);
    RenderCamera cam = cam_down(v3(0, 0, 5), 1.0f, 32, 32);
    float g = 0.21586050f; // sRGB 128 in linear
    for (int pass = 0; pass < 2; pass++) {
        if (pass == 1) {
            s.materials[m].tree->nodes[im].prop[2] = IMAGE_COLORSPACE_NONCOLOR;
            g = 128.0f / 255.0f;
        }
        for (int dev = 0; dev < 2; dev++) {
            float* px = dev == 0 ? cpu_image(&s, &cam, 4) : gpu_image(&s, &cam, 4, NULL);
            if (!px) continue;
            float ul[3], ur[3], ll[3], lr[3];
            region_mean(px, 32, 2, 2, 14, 14, ul);
            region_mean(px, 32, 18, 2, 30, 14, ur);
            region_mean(px, 32, 2, 18, 14, 30, ll);
            region_mean(px, 32, 18, 18, 30, 30, lr);
            bool ok = fabsf(ul[0] - g) < 1e-3f && fabsf(ul[1] - g) < 1e-3f && fabsf(ur[0] - 1.0f) < 1e-3f && ur[1] < 1e-3f &&
                      fabsf(ll[1] - 1.0f) < 1e-3f && ll[0] < 1e-3f && fabsf(lr[2] - 1.0f) < 1e-3f && lr[0] < 1e-3f;
            CHECK(ok, "%s, %s: cinza %.4f (esperado %.4f), vermelho %.3f, verde %.3f, azul %.3f", dev ? "GPU" : "CPU",
                  pass ? "Não-cor" : "sRGB", ul[0], g, ur[0], ll[1], lr[2]);
            free(px);
        }
    }
    scene_clear(&s);
}

// Diffuse plane of albedo 0.5 under one lamp, direct light only, seen from above around (cx, cy).
static int lamp_scene(Scene* s, int type, vec3 at) {
    empty_scene(s);
    s->render.max_bounces = 0;
    int pl = scene_add_primitive(s, PRIM_PLANE, v3(0, 0, 0));
    s->objects[pl].scale = v3(50, 50, 1);
    s->objects[pl].color[0] = s->objects[pl].color[1] = s->objects[pl].color[2] = 0.5f;
    return scene_add_light_type(s, at, type);
}

// Configuration factor of a rectangle a x b parallel to the receiver at height h, with a corner
// right above the receiving point.
static double rect_corner_factor(double a, double b, double h) {
    double x = a / h, y = b / h, sx = sqrt(1.0 + x * x), sy = sqrt(1.0 + y * y);
    return (x / sx * atan(y / sx) + y / sy * atan(x / sy)) / (2.0 * TL_PI);
}

static void test_lamps(void) {
    printf("luzes: sol, holofote e área (valores analíticos)\n");
    static Scene s;
    const float albedo_pi = 0.5f / TL_PI;
    RenderCamera cam = cam_down(v3(0, 0, 0.5f), 0.05f, 8, 8);

    int li = lamp_scene(&s, LIGHT_SUN, v3(3, -2, 5));
    s.objects[li].light_power_w = 2.0f;
    check_both(&s, &cam, 16, albedo_pi * 2.0f, 0.01f, "sol de intensidade 2, de cima");
    s.objects[li].rot.x = TL_DEG2RAD(60.0f);
    check_both(&s, &cam, 16, albedo_pi * 1.0f, 0.01f, "sol a 60 graus");
    s.objects[li].rot.x = 0.0f;
    s.objects[li].light_angle = TL_DEG2RAD(40.0f);
    check_both(&s, &cam, 64, albedo_pi * 2.0f, 0.01f, "sol de 40 graus de diâmetro");
    scene_clear(&s);

    li = lamp_scene(&s, LIGHT_SPOT, v3(0, 0, 2));
    s.objects[li].light_radius = 0.0f;
    // Blender's spot: the intensity of a point light of the same power, P / (4 pi) W/sr.
    float spot_l = albedo_pi * 1000.0f / (4.0f * TL_PI * 4.0f);
    check_both(&s, &cam, 16, spot_l, 0.01f, "holofote de 1000 W a 2 m, no eixo");
    RenderCamera side = cam_down(v3(1.5f, 0, 0.5f), 0.05f, 8, 8); // 37 graus do eixo, fora do cone de 45
    check_both(&s, &side, 16, 0.0f, 0.01f, "holofote fora do cone");
    s.objects[li].light_radius = 0.1f;
    check_both(&s, &cam, 64, spot_l, 0.02f, "holofote com raio 0,1 m");
    scene_clear(&s);

    li = lamp_scene(&s, LIGHT_AREA, v3(0, 0, 1));
    s.objects[li].light_power_w = 100.0f;
    // Radiance P / (pi A) over the square: E = P / A * F.
    float sq = (float)(albedo_pi * 100.0 * 4.0 * rect_corner_factor(0.5, 0.5, 1.0));
    check_both(&s, &cam, 64, sq, 0.01f, "área quadrada de 1 m, 100 W, a 1 m");
    s.objects[li].light_shape = AREA_RECTANGLE;
    s.objects[li].light_size_y = 0.25f;
    float rect = (float)(albedo_pi * 100.0 / 0.25 * 4.0 * rect_corner_factor(0.5, 0.125, 1.0));
    check_both(&s, &cam, 64, rect, 0.01f, "área retangular 1 x 0,25 m");
    s.objects[li].light_shape = AREA_DISK;
    float disk = (float)(albedo_pi * 100.0 / (TL_PI * 0.25) * (0.25 / 1.25)); // F = R^2 / (h^2 + R^2)
    check_both(&s, &cam, 64, disk, 0.01f, "área em disco de 1 m");
    s.objects[li].rot.x = TL_PI; // facing up: the back does not emit
    check_both(&s, &cam, 16, 0.0f, 0.01f, "área virada para cima");
    scene_clear(&s);
}

// Every lamp type, an image texture and a glossy floor: CPU and GPU must agree.
static void test_lamps_parity(void) {
    printf("GPU x CPU: textura de imagem, sol, holofote, área e pontual\n");
    if (!g_gpu_ok) {
        printf("  (pulado: sem GPU)\n");
        return;
    }
    static Scene s;
    int m = 0;
    image_plane_scene(&s, &m);
    s.render.world_color[0] = s.render.world_color[1] = s.render.world_color[2] = 0.05f;
    NodeTree* t = s.materials[m].tree;
    // Image into a Principled base color (Linear interpolation) instead of the emission.
    nodetree_default_material(t);
    int p = nodetree_surface_principled(t);
    int im = nadd(t, NODE_TEX_IMAGE);
    snprintf(t->nodes[im].image, sizeof t->nodes[im].image, "%s", k_test_png);
    nlink(t, im, 0, p, 0);
    t->nodes[p].in[2][0] = 0.3f; // roughness
    s.objects[0].scale = v3(3, 3, 1);
    int sp = scene_add_primitive(&s, PRIM_UV_SPHERE, v3(0, 0, 1));
    mesh_set_smooth(&s.meshes[s.objects[sp].mesh], true);
    int sun = scene_add_light_type(&s, v3(0, 0, 6), LIGHT_SUN);
    s.objects[sun].rot = v3(TL_DEG2RAD(40.0f), 0, TL_DEG2RAD(30.0f));
    s.objects[sun].light_angle = TL_DEG2RAD(5.0f);
    int spot = scene_add_light_type(&s, v3(-2, 0, 3), LIGHT_SPOT);
    s.objects[spot].rot = v3(0, TL_DEG2RAD(-30.0f), 0);
    int area = scene_add_light_type(&s, v3(2, 1, 2.5f), LIGHT_AREA);
    s.objects[area].light_power_w = 300.0f;
    s.objects[area].light_shape = AREA_ELLIPSE;
    s.objects[area].light_size_y = 0.5f;
    int pt = scene_add_light(&s, v3(0, -2, 2));
    s.objects[pt].light_power_w = 200.0f;
    RenderCamera cam = cam_down(v3(0, 0, 6), 3.0f, 64, 64);
    float* a = cpu_image(&s, &cam, 128);
    float* b = gpu_image(&s, &cam, 128, NULL);
    if (a && b) {
        float ma = image_mean(a, 64, 64), mb = image_mean(b, 64, 64);
        CHECK(fabsf(ma - mb) / ma < 0.02f, "brilho médio CPU %.5f x GPU %.5f", ma, mb);
    }
    free(a);
    free(b);
    scene_clear(&s);
}

static void test_file_v6(void) {
    printf("arquivo v6: tipos de luz e imagem do node\n");
    static Scene a, b;
    int im_mat = 0, im = image_plane_scene(&a, &im_mat);
    const char* path = "C:/Imagens/árvore com espaço.png";
    snprintf(a.materials[im_mat].tree->nodes[im].image, TL_IMAGE_PATH_LEN, "%s", path);
    int sun = scene_add_light_type(&a, v3(1, 2, 3), LIGHT_SUN);
    a.objects[sun].light_angle = 0.25f;
    int spot = scene_add_light_type(&a, v3(0, 0, 3), LIGHT_SPOT);
    a.objects[spot].light_spot_size = 1.1f;
    a.objects[spot].light_spot_blend = 0.4f;
    int area = scene_add_light_type(&a, v3(0, 0, 2), LIGHT_AREA);
    a.objects[area].light_shape = AREA_ELLIPSE;
    a.objects[area].light_size = 2.0f;
    a.objects[area].light_size_y = 0.5f;
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    CHECK(scene_save_file(&a, &v, "tlender_test_v6.tlend", err, sizeof err), "salvar: %s", err);
    CHECK(scene_load_file(&b, NULL, "tlender_test_v6.tlend", err, sizeof err), "abrir: %s", err);
    if (b.object_count == a.object_count) {
        const Object *bs = &b.objects[sun], *bp = &b.objects[spot], *ba = &b.objects[area];
        CHECK(bs->light_type == LIGHT_SUN && fabsf(bs->light_angle - 0.25f) < 1e-6f && bp->light_type == LIGHT_SPOT &&
                  fabsf(bp->light_spot_size - 1.1f) < 1e-6f && fabsf(bp->light_spot_blend - 0.4f) < 1e-6f &&
                  ba->light_type == LIGHT_AREA && ba->light_shape == AREA_ELLIPSE && fabsf(ba->light_size - 2.0f) < 1e-6f &&
                  fabsf(ba->light_size_y - 0.5f) < 1e-6f,
              "sol, holofote e área preservados");
    } else {
        CHECK(false, "objetos: %d de %d", b.object_count, a.object_count);
    }
    CHECK(b.material_count == 1 && strcmp(b.materials[0].tree->nodes[im].image, path) == 0, "caminho da imagem (UTF-8, espaços)");
    tl_remove_file("tlender_test_v6.tlend");
    scene_clear(&a);
    scene_clear(&b);
}

static void test_shading(void) {
    test_node_trees();
    test_svm_matches_constants();
    test_checker_emission();
    test_image_texture();
    test_volumes();
    test_volume_node_density();
    test_principled_layers_and_mesh_lights();
    test_lamps();
    test_shading_parity();
    test_lamps_parity();
    test_file_v5();
    test_file_v6();
    tl_remove_file(k_test_png);
}

// `tlender_tests bench-nodes [vol]`: the heavy scene with a node material on every sphere (noise, ramp, bump,
// mix with glossy) and, with "vol", a smoke cube (noise -> ramp -> density). GPU 256 spp at 960x540; the first
// line is the pipeline creation (driver compile).
static int bench_nodes(bool with_volume) {
    static Scene s;
    build_heavy_scene(&s);
    s.render.res_percent = 50;
    s.render.samples = 256;
    s.render.volume_bounces = 1;
    int m = scene_add_material(&s, "Nodes");
    NodeTree* t = s.materials[m].tree;
    int p = nodetree_surface_principled(t), o = nodetree_output_node(t);
    int noise = nadd(t, NODE_TEX_NOISE), ramp = nadd(t, NODE_COLOR_RAMP), bump = nadd(t, NODE_BUMP);
    int glossy = nadd(t, NODE_BSDF_GLOSSY), mix = nadd(t, NODE_MIX_SHADER), lw = nadd(t, NODE_LAYER_WEIGHT);
    t->nodes[noise].in[2][0] = 8.0f;
    t->nodes[ramp].ramp[0][1] = 0.8f;
    t->nodes[ramp].ramp[0][2] = 0.1f;
    t->nodes[ramp].ramp[0][3] = 0.1f;
    t->nodes[bump].in[0][0] = 0.4f;
    t->nodes[bump].in[1][0] = 0.05f;
    nlink(t, noise, 0, ramp, 0);
    nlink(t, ramp, 0, p, 0);
    nlink(t, noise, 0, bump, 2);
    nlink(t, bump, 0, p, 5);
    nlink(t, p, 0, mix, 1);
    nlink(t, glossy, 0, mix, 2);
    nlink(t, lw, 1, mix, 0);
    nlink(t, mix, 0, o, 0);
    for (int i = 0; i < s.object_count; i++)
        if (s.objects[i].type == OBJ_MESH && i > 0) object_set_material(&s.objects[i], m);
    if (with_volume) {
        int cube = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 3));
        s.objects[cube].scale = v3(8, 8, 3);
        int vm = mat_new(&s, "Fumaça");
        NodeTree* vt = s.materials[vm].tree;
        int vo = nadd(vt, NODE_OUTPUT_MATERIAL), pv = nadd(vt, NODE_PRINCIPLED_VOLUME), vn = nadd(vt, NODE_TEX_NOISE);
        int vr = nadd(vt, NODE_COLOR_RAMP);
        vt->nodes[vn].in[2][0] = 0.5f;
        vt->nodes[vr].ramp[0][0] = 0.45f;
        vt->nodes[vr].ramp[1][0] = 0.6f;
        nlink(vt, vn, 0, vr, 0);
        nlink(vt, vr, 0, pv, 1);
        nlink(vt, pv, 0, vo, 1);
        object_set_material(&s.objects[cube], vm);
    }
    char err[256] = "";
    GpuDevice dev;
    if (!gpu_device_create_headless(&dev, err, sizeof err)) {
        printf("sem GPU: %s\n", err);
        return 1;
    }
    float* color = malloc((size_t)960 * 540 * 12);
    for (int run = 0; run <= 3; run++) {
        double t0 = tl_time_seconds();
        GpuRenderJob* job = gpu_render_start(&dev, &s, err, sizeof err);
        if (!job) {
            printf("erro: %s\n", err);
            return 1;
        }
        gpu_render_wait(job);
        RenderStatus st;
        gpu_render_get_status(job, &st);
        gpu_render_read(job, color, NULL, NULL);
        if (run == 0) printf("BENCH nodes%s: 1º job (com o pipeline) %.2f s\n", with_volume ? "+volume" : "", tl_time_seconds() - t0);
        else printf("BENCH nodes%s GPU 256 spp run %d: %.3f s, média %.5f\n", with_volume ? "+volume" : "", run, st.elapsed,
                    image_mean(color, 960, 540));
        if (run == 3) save_png(color, 960, 540, with_volume ? "tlender_nodes_vol.png" : "tlender_nodes.png");
        gpu_render_free(job);
    }
    free(color);
    gpu_device_destroy(&dev);
    scene_clear(&s);
    return 0;
}
