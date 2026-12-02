// The simulation materials' nodes (nodes_sim.inc, svm_sim_nodes.inc, kernel/kernel_svm_sim.h): the node table, every
// node compiling alone, the textures finite and deterministic (the kernel functions directly), Brick and Magic against
// Cycles 5.1 (tests/data/simnodes/cycles_textures.txt from tools/cycles_simnodes.py), every shader on the CPU and the
// GPU (finite, alike), energy at most 1 in a furnace, the wetness converter, the presets. Included by test_core.c after
// test_shading.c (mat_new, nadd, nlink, cam_down, cpu_image, gpu_image, empty_scene).
#include "kernel/kernel_compat.h"
#include "kernel/kernel_types.h"
// the textures read no scene data: kernel_globals.h only needs the declaration
static inline float kfetch(const KernelGlobals* kg, int i) {
    (void)kg, (void)i;
    return 0.0f;
}
#include "kernel/kernel_svm_sim.h"
#include "material_presets.h"
#include "mesh_attr.h"
#include "blend_import.h"
#include "blend_export.h"

static const int SIM_TEXTURES[] = { NODE_TEX_BRICK, NODE_TEX_MAGIC, NODE_TEX_WEAVE, NODE_TEX_CRACKS,
                                    NODE_TEX_STONES, NODE_TEX_GRAINS, NODE_TEX_OCEAN, NODE_TEX_FIBERS };
static const int SIM_SHADERS[] = { NODE_SIM_WATER, NODE_SIM_WATER_TOON, NODE_SIM_FABRIC, NODE_SIM_SOIL,
                                   NODE_SIM_MUD,   NODE_SIM_SAND,       NODE_SIM_SNOW,   NODE_SIM_ICE,
                                   NODE_SIM_ROCK,  NODE_SIM_BARK,       NODE_SIM_LEAF,   NODE_SIM_LAVA };
#define SIM_NTEX ((int)(sizeof SIM_TEXTURES / sizeof SIM_TEXTURES[0]))
#define SIM_NSHADERS ((int)(sizeof SIM_SHADERS / sizeof SIM_SHADERS[0]))

// --- The node table ---

static void test_simnodes_defs(void) {
    printf("simnodes: tabela de nodes\n");
    struct { int type, nin, nout; } direct[] = {
        { NODE_TEX_BRICK, NIN_TEX_BRICK, NOUT_TEX_BRICK }, { NODE_TEX_MAGIC, NIN_TEX_MAGIC, NOUT_TEX_MAGIC },
        { NODE_TEX_WEAVE, NIN_TEX_WEAVE, NOUT_TEX_WEAVE }, { NODE_TEX_OCEAN, NIN_TEX_OCEAN, NOUT_TEX_OCEAN },
        { NODE_TEX_FIBERS, NIN_TEX_FIBERS, NOUT_TEX_FIBERS },
    };
    for (int i = 0; i < (int)(sizeof direct / sizeof direct[0]); i++) {
        const NodeDef* d = node_def(direct[i].type);
        CHECK(d && d->nin == direct[i].nin && d->nout == direct[i].nout, "%s: %d entradas e %d saídas da instrução",
              d ? d->idname : "?", direct[i].nin, direct[i].nout);
    }
    int all[SIM_NTEX + SIM_NSHADERS + 1], na = 0;
    for (int i = 0; i < SIM_NTEX; i++) all[na++] = SIM_TEXTURES[i];
    for (int i = 0; i < SIM_NSHADERS; i++) all[na++] = SIM_SHADERS[i];
    all[na++] = NODE_SIM_WETNESS;
    bool ok = true;
    for (int i = 0; i < na; i++) {
        const NodeDef* d = node_def(all[i]);
        ok = ok && d && node_def_by_idname(d->idname) == d && d->nout > 0;
        for (int k = 0; d && k < d->nin; k++) ok = ok && d->in[k].name && d->in[k].label;
    }
    CHECK(ok, "%d nodes novos com identificador único, rótulos e saídas", na);
    // Blender's defaults
    Node n;
    node_init(&n, NODE_TEX_BRICK);
    CHECK(n.prop[0] + 1 == 2 && n.prop[1] + 1 == 2 && fabsf(n.in[4][0] - 5.0f) < 1e-6f && fabsf(n.in[5][0] - 0.02f) < 1e-6f &&
              fabsf(n.in[8][0] - 0.5f) < 1e-6f && fabsf(n.in[9][0] - 0.25f) < 1e-6f && fabsf(n.in[10][0] - 0.5f) < 1e-6f &&
              fabsf(n.in[11][0] - 1.0f) < 1e-6f,
          "Tijolos: padrões do Blender (frequências 2, escala 5, argamassa 0,02, 0,5 × 0,25, deslocamento 0,5)");
    node_init(&n, NODE_TEX_MAGIC);
    CHECK(n.prop[0] == 2 && fabsf(n.in[1][0] - 5.0f) < 1e-6f && fabsf(n.in[2][0] - 1.0f) < 1e-6f,
          "Mágica: padrões do Blender (profundidade 2, escala 5, distorção 1)");
    CHECK(svm_is_sim_shader(NODE_SIM_WATER) && svm_is_sim_shader(NODE_SIM_LAVA) && !svm_is_sim_shader(NODE_SIM_WETNESS) &&
              !svm_is_sim_shader(NODE_BSDF_PRINCIPLED),
          "shaders de simulação reconhecidos (o Molhado é um conversor)");
}

// --- Compiling every node alone ---

// A material whose surface is the node: shaders directly, textures and converters through an Emission of output 0.
static void sim_tree(NodeTree* t, int type) {
    nodetree_init(t);
    int n = nadd(t, type), o = nadd(t, NODE_OUTPUT_MATERIAL);
    const NodeDef* d = node_def(type);
    if (d->out[0].type == SOCK_SHADER) {
        nlink(t, n, 0, o, 0);
        if (d->nout > 1 && d->out[1].type == SOCK_SHADER) nlink(t, n, 1, o, 1); // water's volume
        return;
    }
    int e = nadd(t, NODE_EMISSION);
    nlink(t, n, 0, e, 0);
    nlink(t, e, 0, o, 0);
}

static void test_simnodes_compile(void) {
    printf("simnodes: cada node compila sozinho\n");
    NodeTree* t = malloc(sizeof *t);
    int types[SIM_NTEX + SIM_NSHADERS + 1], nt = 0;
    for (int i = 0; i < SIM_NTEX; i++) types[nt++] = SIM_TEXTURES[i];
    for (int i = 0; i < SIM_NSHADERS; i++) types[nt++] = SIM_SHADERS[i];
    types[nt++] = NODE_SIM_WETNESS;
    int worst_stack = 0, worst_code = 0;
    for (int i = 0; i < nt; i++) {
        sim_tree(t, types[i]);
        SvmCompiled c;
        svm_compile_material(t, &c, false);
        CHECK(c.ok && c.surface_entry >= 0, "%s compila (%s)", node_def(types[i])->idname, c.ok ? "ok" : c.error);
        if (c.stack_used > worst_stack) worst_stack = c.stack_used;
        if (c.code_len > worst_code) worst_code = c.code_len;
        svm_compiled_free(&c);
    }
    printf("  pior pilha %d floats, maior programa %d palavras\n", worst_stack, worst_code);
    CHECK(worst_stack <= SVM_STACK_SIZE, "pilha da VM dentro do limite (%d)", worst_stack);
    // Water with its volume output linked: a volume program too; otherwise only the surface
    sim_tree(t, NODE_SIM_WATER);
    SvmCompiled c;
    svm_compile_material(t, &c, false);
    int flags;
    memcpy(&flags, &c.kmat[KMAT_FLAGS], sizeof flags);
    CHECK(c.ok && c.volume_entry >= 0 && (flags & KMAT_FLAG_VOLUME), "Água: absorção de volume pela saída Volume");
    svm_compiled_free(&c);
    // Lava is a light (an emissive surface)
    sim_tree(t, NODE_SIM_LAVA);
    svm_compile_material(t, &c, false);
    memcpy(&flags, &c.kmat[KMAT_FLAGS], sizeof flags);
    CHECK(c.ok && (flags & KMAT_FLAG_EMISSIVE), "Lava: superfície emissora (amostrada como luz)");
    svm_compiled_free(&c);
    free(t);
}

// --- The textures directly (the kernel's functions on the CPU) ---

static void test_simnodes_textures(void) {
    printf("simnodes: texturas finitas, determinísticas e nos intervalos\n");
    uint32_t seed = 1234567u;
    bool finite = true, ranges = true, det = true;
    float mortar_frac = 0.0f, crack_frac = 0.0f, grain_gap = 0.0f, warp_frac = 0.0f;
    int N = 20000;
    for (int i = 0; i < N; i++) {
        float r[3];
        for (int k = 0; k < 3; k++) {
            seed = seed * 1664525u + 1013904223u;
            r[k] = ((float)(seed >> 8) / 16777216.0f) * 20.0f - 10.0f;
        }
        vec3 p = v3(r[0], r[1], r[2]);
        float2 b = tex_brick(v3_scale(p, 5.0f), 0.02f, 0.1f, 0.0f, 0.5f, 0.25f, 0.5f, 2, 1.0f, 2);
        vec3 mg = tex_magic(v3_scale(p, 5.0f), 2, 1.0f);
        WeaveResult w = tex_weave(p, i % WEAVE_PATTERNS, 6.0f, 0.85f, v3(0.6f, 0.6f, 0.6f), v3(0.8f, 0.8f, 0.8f), 0.5f, 0.15f);
        float cw = i % CELLS_MODES == CELLS_GRAINS ? 0.9f : 0.06f;
        CellsResult c = tex_cells(p, i % CELLS_MODES, 3.0f, cw, 0.4f, 0.5f, 1.0f, 0.5f, 27);
        float2 o = tex_ocean(p, 2.0f, 0.3f, 0.5f, 0.5f, 8.0f, 1.5f, (i & 1) != 0);
        float2 f = tex_fibers(p, i % 3, 3.0f, 8.0f, 4.0f, 0.55f, 0.3f, 3);
        float vals[] = { b.x, b.y, mg.x, mg.y, mg.z, w.color.x, w.height, w.warp, c.gap, c.height, c.random, c.dist,
                         c.rvec.x, c.rvec.y, c.rvec.z, o.x, o.y, f.x, f.y };
        for (int k = 0; k < (int)(sizeof vals / sizeof vals[0]); k++) finite = finite && isfinite(vals[k]);
        ranges = ranges && b.x >= 0 && b.x <= 1 && b.y >= 0 && b.y <= 1 && w.height >= 0 && w.height <= 1 && c.gap >= 0 &&
                 c.gap <= 1 && c.height >= 0 && c.height <= 1.0001f && c.random >= 0 && c.random <= 1 && fabsf(c.rvec.x) <= 1 &&
                 o.x >= -0.001f && o.x <= 1.001f && o.y >= 0 && o.y <= 1 && f.x >= -0.05f && f.x <= 1.05f && f.y >= 0 && f.y <= 1.05f;
        CellsResult c2 = tex_cells(p, i % CELLS_MODES, 3.0f, cw, 0.4f, 0.5f, 1.0f, 0.5f, 27);
        float2 o2 = tex_ocean(p, 2.0f, 0.3f, 0.5f, 0.5f, 8.0f, 1.5f, (i & 1) != 0);
        det = det && c2.gap == c.gap && c2.height == c.height && o2.x == o.x;
        mortar_frac += b.y >= 0.999f ? 1.0f : 0.0f;
        if (i % CELLS_MODES == CELLS_CRACKS) crack_frac += c.gap > 0.5f ? 1.0f : 0.0f;
        if (i % CELLS_MODES == CELLS_GRAINS) grain_gap += c.gap > 0.5f ? 1.0f : 0.0f;
        warp_frac += w.warp;
    }
    CHECK(finite, "todas as saídas finitas em %d pontos", N);
    CHECK(ranges, "saídas nos intervalos documentados");
    CHECK(det, "mesmo ponto, mesmo valor");
    mortar_frac /= (float)N, crack_frac /= (float)(N / 3), grain_gap /= (float)(N / 3), warp_frac /= (float)N;
    printf("  argamassa %.3f, rachaduras %.3f, entre grãos %.3f, urdidura por cima %.3f\n", mortar_frac, crack_frac, grain_gap, warp_frac);
    CHECK(mortar_frac > 0.05f && mortar_frac < 0.4f, "tijolos: uma parte é argamassa (%.3f)", mortar_frac);
    CHECK(crack_frac > 0.01f && crack_frac < 0.4f, "rachaduras finas (%.3f)", crack_frac);
    CHECK(grain_gap > 0.01f && grain_gap < 0.8f, "grãos com espaço entre eles (%.3f)", grain_gap);
    CHECK(warp_frac > 0.3f && warp_frac < 0.8f, "trama: urdidura e trama por cima (%.3f)", warp_frac);
    // The tileable ocean repeats every 1 / scale
    float worst = 0.0f;
    for (int i = 0; i < 200; i++) {
        vec3 p = v3(0.013f * (float)i, 0.37f + 0.007f * (float)i, 0.0f);
        float2 a = tex_ocean(p, 2.0f, 0.4f, 0.6f, 0.5f, 8.0f, 0.7f, true);
        float2 b = tex_ocean(v3_add(p, v3(0.5f, -1.0f, 0.0f)), 2.0f, 0.4f, 0.6f, 0.5f, 8.0f, 0.7f, true);
        worst = fmaxf(worst, fabsf(a.x - b.x));
    }
    CHECK(worst < 1e-3f, "oceano repetível: igual a cada 1 / escala (diferença %.5f)", worst);
    // Satin has long warp floats; plain has half and half
    float up[WEAVE_PATTERNS] = { 0 };
    for (int pat = 0; pat < WEAVE_PATTERNS; pat++)
        for (int i = 0; i < 20; i++)
            for (int j = 0; j < 20; j++) up[pat] += weave_warp_up(pat, i, j) / 400.0f;
    CHECK(fabsf(up[WEAVE_PLAIN] - 0.5f) < 1e-6f && fabsf(up[WEAVE_TWILL] - 0.5f) < 1e-6f && up[WEAVE_SATIN] > 0.75f &&
              fabsf(up[WEAVE_BASKET] - 0.5f) < 1e-6f,
          "padrões de trama (tela %.2f, sarja %.2f, cetim %.2f, cesta %.2f)", up[0], up[1], up[2], up[3]);
}

// --- Against Cycles: Brick and Magic ---

static void test_simnodes_cycles(void) {
    printf("simnodes: Tijolos e Mágica contra o Cycles 5.1\n");
    char path[600];
    snprintf(path, sizeof path, "%s/tests/data/simnodes/cycles_textures.txt", TLENDER_SOURCE_DIR);
    FILE* f = fopen(path, "r");
    CHECK(f != NULL, "referência %s", path);
    if (!f) return;
    int ncase = 0, W = 0, H = 0, B = 0;
    if (fscanf(f, "%d %d %d %d", &ncase, &W, &H, &B) != 4 || ncase != 5 || W <= 0 || B <= 0) {
        CHECK(false, "cabeçalho da referência");
        fclose(f);
        return;
    }
    int gw = W / B, gh = H / B;
    float* ref = malloc(sizeof(float) * 3 * (size_t)gw * gh);
    for (int ci = 0; ci < ncase; ci++) {
        char name[64];
        if (fscanf(f, "%63s", name) != 1) break;
        for (int k = 0; k < gw * gh * 3; k++)
            if (fscanf(f, "%f", &ref[k]) != 1) ref[k] = 0.0f;
        static Scene s;
        empty_scene(&s);
        int pl = scene_add_primitive(&s, PRIM_PLANE, v3(0, 0, 0));
        int m = mat_new(&s, name);
        NodeTree* t = s.materials[m].tree;
        bool brick = strncmp(name, "brick", 5) == 0;
        int tc = nadd(t, NODE_TEX_COORD), tx = nadd(t, brick ? NODE_TEX_BRICK : NODE_TEX_MAGIC);
        int e = nadd(t, NODE_EMISSION), o = nadd(t, NODE_OUTPUT_MATERIAL);
        nlink(t, tc, 3, tx, 0);
        nlink(t, tx, 0, e, 0);
        nlink(t, e, 0, o, 0);
        Node* n = &t->nodes[tx];
        if (strcmp(name, "brick_custom") == 0) {
            n->prop[0] = 3 - 1, n->prop[1] = 2 - 1;
            n->in[10][0] = 0.3f, n->in[11][0] = 0.6f;
            n->in[4][0] = 3.0f, n->in[5][0] = 0.05f, n->in[6][0] = 0.5f, n->in[7][0] = 0.2f, n->in[8][0] = 0.7f, n->in[9][0] = 0.3f;
            nset(t, tx, 1, 0.9f, 0.3f, 0.1f);
            nset(t, tx, 2, 0.2f, 0.5f, 0.8f);
            nset(t, tx, 3, 0.6f, 0.6f, 0.2f);
        } else if (strcmp(name, "magic_deep") == 0) {
            n->prop[0] = 5, n->in[1][0] = 3.0f, n->in[2][0] = 2.3f;
        } else if (strcmp(name, "magic_flat") == 0) {
            n->prop[0] = 0, n->in[1][0] = 1.5f, n->in[2][0] = 1.0f; // with 0 the colors go negative (Cycles keeps them)
        }
        object_set_material(&s.objects[pl], m);
        scene_evaluate(&s, -1);
        RenderCamera cam = cam_down(v3(0, 0, 3), 1.0f, W, H);
        for (int dev = 0; dev < 2; dev++) {
            float* img = dev == 0 ? cpu_image(&s, &cam, 64) : gpu_image(&s, &cam, 64, NULL);
            if (!img) continue;
            double err = 0.0, worst = 0.0;
            for (int by = 0; by < gh; by++)
                for (int bx = 0; bx < gw; bx++) {
                    float mean[3];
                    // the reference's rows start at the bottom, the render's at the top
                    region_mean(img, W, bx * B, H - (by + 1) * B, (bx + 1) * B, H - by * B, mean);
                    for (int k = 0; k < 3; k++) {
                        double d = fabs((double)mean[k] - ref[(by * gw + bx) * 3 + k]);
                        err += d;
                        if (d > worst) worst = d;
                    }
                }
            err /= (double)(gw * gh * 3);
            CHECK(err < 0.01 && worst < 0.15, "%s (%s): erro médio %.4f, pior bloco %.3f", name, dev ? "GPU" : "CPU", err, worst);
            free(img);
        }
        scene_clear(&s);
    }
    free(ref);
    fclose(f);
}

// --- Every shader and texture rendered: finite, deterministic, CPU and GPU alike ---

// A UV sphere with the node's material under a sun and a dim world, seen from above
static void sim_shaded_scene(Scene* s, int type) {
    empty_scene(s);
    s->render.world_color[0] = s->render.world_color[1] = s->render.world_color[2] = 0.1f;
    int sp = scene_add_primitive(s, PRIM_UV_SPHERE, v3(0, 0, 0));
    int m = mat_new(s, "sim");
    sim_tree(s->materials[m].tree, type);
    object_set_material(&s->objects[sp], m);
    int sun = scene_add_light(s, v3(0, 0, 3));
    s->objects[sun].light_type = LIGHT_SUN;
    s->objects[sun].light_power_w = 3.0f;
    s->objects[sun].rot = v3(0.5f, 0.2f, 0.7f);
    scene_evaluate(s, -1);
}

static void test_simnodes_render(void) {
    printf("simnodes: render de cada node (finito, determinístico, CPU × GPU)\n");
    int types[SIM_NTEX + SIM_NSHADERS + 1], nt = 0;
    for (int i = 0; i < SIM_NTEX; i++) types[nt++] = SIM_TEXTURES[i];
    for (int i = 0; i < SIM_NSHADERS; i++) types[nt++] = SIM_SHADERS[i];
    types[nt++] = NODE_SIM_WETNESS;
    for (int i = 0; i < nt; i++) {
        if (getenv("TLENDER_SIMNODES_VERBOSE")) printf("  [%s]\n", node_def(types[i])->idname);
        static Scene s;
        sim_shaded_scene(&s, types[i]);
        RenderCamera cam = cam_down(v3(0, 0, 3), 1.2f, 32, 32);
        float* a = cpu_image(&s, &cam, 32);
        float* a2 = cpu_image(&s, &cam, 32);
        float* b = gpu_image(&s, &cam, 32, NULL);
        const char* id = node_def(types[i])->idname;
        bool finite = a && a2;
        float diff = 0.0f;
        for (int k = 0; a && a2 && k < 32 * 32 * 3; k++) {
            finite = finite && isfinite(a[k]) && a[k] >= 0.0f;
            diff = fmaxf(diff, fabsf(a[k] - a2[k]));
        }
        bool same = a && a2 && diff <= 1e-3f * fmaxf(image_mean(a, 32, 32), 1e-2f);
        float ma = a ? image_mean(a, 32, 32) : -1.0f, mb = b ? image_mean(b, 32, 32) : ma;
        CHECK(finite && ma > 0.003f, "%s: imagem finita e visível (média %.4f)", id, ma);
        CHECK(same, "%s: mesmo render duas vezes, a mesma imagem (diferença máx. %.2g)", id, diff);
        if (b) CHECK(fabsf(ma - mb) <= 0.05f * ma + 3e-3f, "%s: CPU %.4f × GPU %.4f", id, ma, mb);
        free(a), free(a2), free(b);
        scene_clear(&s);
    }
}

// --- Energy: a sphere of each shader in a white furnace reflects at most what arrives ---

static void test_simnodes_energy(void) {
    printf("simnodes: energia dos shaders (forno branco)\n");
    for (int i = 0; i < SIM_NSHADERS; i++) {
        int type = SIM_SHADERS[i];
        if (type == NODE_SIM_LAVA || type == NODE_SIM_WATER_TOON) continue; // emitters
        static Scene s;
        scene_init_empty(&s);
        int sp = scene_add_primitive(&s, PRIM_ICO_SPHERE, v3(0, 0, 0));
        int m = mat_new(&s, "furnace");
        NodeTree* t = s.materials[m].tree;
        sim_tree(t, type);
        // white materials: the color inputs at 1 (the rest as is)
        Node* n = &t->nodes[0];
        const NodeDef* d = node_def(type);
        for (int k = 0; k < d->nin; k++)
            if (d->in[k].type == SOCK_COLOR) n->in[k][0] = n->in[k][1] = n->in[k][2] = 1.0f;
        if (type == NODE_SIM_WATER) nodetree_unlink_input(t, 1, 1); // no absorbing volume
        object_set_material(&s.objects[sp], m);
        s.render.world_color[0] = s.render.world_color[1] = s.render.world_color[2] = 1.0f;
        s.render.world_strength = 1.0f;
        s.render.max_bounces = 16;
        s.render.transmission_bounces = 16;
        s.render.glossy_bounces = 16;
        s.render.diffuse_bounces = 16;
        scene_evaluate(&s, -1);
        RenderCamera cam = cam_down(v3(0, 0, 3), 0.7f, 16, 16);
        float* a = cpu_image(&s, &cam, 256);
        float mx = 0.0f;
        for (int k = 0; a && k < 16 * 16 * 3; k++) mx = fmaxf(mx, a[k]);
        float mean = a ? image_mean(a, 16, 16) : 9.0f;
        CHECK(a && mean <= 1.02f && mx <= 1.3f, "%s: radiância média %.4f <= 1 (pior pixel %.3f)", d->idname, mean, mx);
        free(a);
        scene_clear(&s);
    }
}

// --- Wetness ---

static void test_simnodes_wetness(void) {
    printf("simnodes: Molhado escurece, alisa e cobre de água\n");
    static Scene s;
    float col[2][3], expected_dark = 0.0f;
    for (int wet = 0; wet < 2; wet++) {
        empty_scene(&s);
        int pl = scene_add_primitive(&s, PRIM_PLANE, v3(0, 0, 0));
        int m = mat_new(&s, "wet");
        NodeTree* t = s.materials[m].tree;
        int w = nadd(t, NODE_SIM_WETNESS), e = nadd(t, NODE_EMISSION), o = nadd(t, NODE_OUTPUT_MATERIAL);
        nset(t, w, 0, 0.6f, 0.4f, 0.2f);
        t->nodes[w].in[2][0] = wet ? 1.0f : 0.0f;
        t->nodes[w].in[3][0] = 1.0f;
        nlink(t, w, 0, e, 0);
        nlink(t, e, 0, o, 0);
        object_set_material(&s.objects[pl], m);
        scene_evaluate(&s, -1);
        RenderCamera cam = cam_down(v3(0, 0, 3), 0.5f, 8, 8);
        float* a = cpu_image(&s, &cam, 4);
        if (a) region_mean(a, 8, 0, 0, 8, 8, col[wet]);
        free(a);
        scene_clear(&s);
    }
    // dry: the color as is; wet with porosity 1: color^2.5 * 0.65
    expected_dark = powf(0.6f, 2.5f) * 0.65f;
    CHECK(fabsf(col[0][0] - 0.6f) < 2e-3f && fabsf(col[0][2] - 0.2f) < 2e-3f, "seco: a cor como está (%.3f %.3f)", col[0][0], col[0][2]);
    CHECK(fabsf(col[1][0] - expected_dark) < 2e-3f && col[1][2] < col[1][0] * 0.2f, "molhado: mais escuro e saturado (%.3f, esperado %.3f)",
          col[1][0], expected_dark);
}

// --- Mesh attributes: the Attribute node by name, the Color Attribute node, a vertex group, a missing name ---

static void test_simnodes_attr_data(void) {
    printf("simnodes: atributos da malha (dados)\n");
    Mesh m;
    memset(&m, 0, sizeof m);
    Scene* s = calloc(1, sizeof *s);
    scene_init_empty(s);
    int pl = scene_add_primitive(s, PRIM_PLANE, v3(0, 0, 0));
    Mesh* pm = &s->meshes[s->objects[pl].mesh];
    float* w = mesh_attr_ensure(pm, "wetness", MESH_ATTR_POINT, 1, false);
    CHECK(w && mesh_attr_find(pm, "wetness") && !mesh_attr_find(pm, "foam"), "atributo criado e achado pelo nome");
    for (uint32_t v = 0; w && v < pm->vert_count; v++) w[v] = pm->co[v].x > 0.0f ? 1.0f : 0.0f;
    mesh_attr_changed(pm, "wetness");
    float* c = mesh_attr_ensure(pm, "Col", MESH_ATTR_CORNER, 4, true);
    for (uint32_t l = 0; c && l < pm->loop_count; l++) c[l * 4] = 0.2f, c[l * 4 + 1] = 0.4f, c[l * 4 + 2] = 0.6f, c[l * 4 + 3] = 0.5f;
    CHECK(mesh_attr_first_color(pm) == mesh_attr_find(pm, "Col"), "o primeiro atributo de cor");
    mesh_copy(&m, pm);
    const MeshAttr* a = mesh_attr_find(&m, "wetness");
    CHECK(a && a->count == pm->vert_count && memcmp(a->data, w, sizeof(float) * pm->vert_count) == 0, "a cópia da malha leva os atributos");
    // the base mesh written after the copy wins over the copy's stale values
    w[0] = 0.5f;
    mesh_attr_changed(pm, "wetness");
    const Mesh* owner = NULL;
    const MeshAttr* p = mesh_attr_pick(&m, pm, "wetness", &owner);
    CHECK(p && owner == pm, "o atributo gravado por último (a malha base, depois da cópia)");
    mesh_free(&m);
    // a new vertex grows the point attributes (zero; mesh_attr.h keeps them through the topology functions)
    mesh_add_vert(pm, v3(5, 5, 5));
    const MeshAttr* g = mesh_attr_find(pm, "wetness");
    CHECK(g && g->count == pm->vert_count && g->data[pm->vert_count - 1] == 0.0f, "vértice novo: o atributo cresce com zero");
    CHECK(mesh_attr_remove(pm, "wetness") && !mesh_attr_find(pm, "wetness"), "remover");
    scene_clear(s);
    free(s);
}

// A plane whose wetness goes 0 -> 1 along X (a mesh attribute), through an Emission: dark on the left, bright on the
// right; the same through a vertex group; Color Attribute ("" = the first one); a missing name reads zero
static void test_simnodes_attr_render(void) {
    printf("simnodes: atributos da malha no render (CPU × GPU)\n");
    for (int mode = 0; mode < 4; mode++) {
        static Scene s;
        empty_scene(&s);
        int pl = scene_add_primitive(&s, PRIM_PLANE, v3(0, 0, 0));
        Mesh* pm = &s.meshes[s.objects[pl].mesh];
        if (mode == 1) {
            int g = mesh_vgroup_add(pm, "wetness");
            for (uint32_t v = 0; v < pm->vert_count; v++) pm->vgroups[g].w[v] = pm->co[v].x > 0.0f ? 1.0f : 0.0f;
        } else {
            float* w = mesh_attr_ensure(pm, "wetness", MESH_ATTR_POINT, 1, false);
            for (uint32_t v = 0; v < pm->vert_count; v++) w[v] = pm->co[v].x > 0.0f ? 1.0f : 0.0f;
            float* c = mesh_attr_ensure(pm, "Col", MESH_ATTR_CORNER, 4, true);
            for (uint32_t l = 0; l < pm->loop_count; l++) c[l * 4] = 0.2f, c[l * 4 + 1] = 0.4f, c[l * 4 + 2] = 0.6f, c[l * 4 + 3] = 1.0f;
        }
        int m = mat_new(&s, "attr");
        NodeTree* t = s.materials[m].tree;
        int at = nadd(t, mode == 2 ? NODE_COLOR_ATTRIBUTE : NODE_ATTRIBUTE), e = nadd(t, NODE_EMISSION), o = nadd(t, NODE_OUTPUT_MATERIAL);
        snprintf(t->nodes[at].image, sizeof t->nodes[at].image, "%s", mode == 3 ? "nope" : mode == 2 ? "" : "wetness");
        nlink(t, at, 0, e, 0);
        nlink(t, e, 0, o, 0);
        object_set_material(&s.objects[pl], m);
        scene_evaluate(&s, -1);
        RenderCamera cam = cam_down(v3(0, 0, 3), 1.0f, 32, 8);
        static const char* const names[] = { "atributo", "grupo de vértices", "atributo de cor", "nome que não existe" };
        for (int dev = 0; dev < 2; dev++) {
            float* img = dev ? gpu_image(&s, &cam, 4, NULL) : cpu_image(&s, &cam, 4);
            if (!img) continue;
            float left[3], mid[3], right[3];
            region_mean(img, 32, 0, 0, 4, 8, left);
            region_mean(img, 32, 14, 0, 18, 8, mid);
            region_mean(img, 32, 28, 0, 32, 8, right);
            if (mode <= 1)
                CHECK(left[0] < 0.1f && fabsf(mid[0] - 0.5f) < 0.05f && right[0] > 0.9f, "%s (%s): %.3f, %.3f, %.3f da esquerda à direita",
                      names[mode], dev ? "GPU" : "CPU", left[0], mid[0], right[0]);
            else if (mode == 2)
                CHECK(fabsf(mid[0] - 0.2f) < 0.01f && fabsf(mid[1] - 0.4f) < 0.01f && fabsf(mid[2] - 0.6f) < 0.01f,
                      "%s (%s): %.3f %.3f %.3f", names[mode], dev ? "GPU" : "CPU", mid[0], mid[1], mid[2]);
            else
                CHECK(left[0] == 0.0f && right[0] == 0.0f, "%s (%s): zero", names[mode], dev ? "GPU" : "CPU");
            free(img);
        }
        scene_clear(&s);
    }
}

// --- Files: .tlend v48 and Blender's Brick / Magic / Attribute / Color Attribute ---

static int sim_find(const NodeTree* t, int type) {
    for (int i = 0; t && i < t->node_count; i++)
        if (t->nodes[i].type == type) return i;
    return -1;
}

static void test_simnodes_files(void) {
    printf("simnodes: .tlend v48 e .blend\n");
    static Scene a, b;
    scene_init_empty(&a);
    int m = mat_new(&a, "sim");
    NodeTree* t = a.materials[m].tree;
    int br = nadd(t, NODE_TEX_BRICK), at = nadd(t, NODE_ATTRIBUTE), fa = nadd(t, NODE_SIM_FABRIC), o = nadd(t, NODE_OUTPUT_MATERIAL);
    t->nodes[br].prop[0] = 4, t->nodes[br].in[10][0] = 0.25f;
    snprintf(t->nodes[at].image, sizeof t->nodes[at].image, "%s", "foam level");
    t->nodes[fa].prop[0] = 2, t->nodes[fa].in[2][0] = 33.0f;
    nlink(t, br, 0, fa, 0);
    nlink(t, at, 2, fa, 4);
    nlink(t, fa, 0, o, 0);
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    const char* path = "tlender_test_simnodes.tlend";
    CHECK(scene_save_file(&a, &v, path, err, sizeof err), "salvar: %s", err);
    CHECK(scene_load_file(&b, NULL, path, err, sizeof err), "abrir: %s", err);
    const NodeTree* bt = b.material_count == 1 ? b.materials[0].tree : NULL;
    int bbr = sim_find(bt, NODE_TEX_BRICK), bat = sim_find(bt, NODE_ATTRIBUTE), bfa = sim_find(bt, NODE_SIM_FABRIC);
    CHECK(bbr >= 0 && bat >= 0 && bfa >= 0 && bt->nodes[bbr].prop[0] == 4 && fabsf(bt->nodes[bbr].in[10][0] - 0.25f) < 1e-6f &&
              strcmp(bt->nodes[bat].image, "foam level") == 0 && bt->nodes[bfa].prop[0] == 2 && bt->link_count == 3,
          "v48: tijolos, o nome do atributo e o tecido voltam");
    scene_clear(&a);
    scene_clear(&b);
    remove(path);
    // Blender 4.0 and 5.1 files (tools/simnodes_blend.py)
    static const char* const tags[] = { "v400", "v501" };
    for (int k = 0; k < 2; k++) {
        char bp[512];
        snprintf(bp, sizeof bp, "%s/tests/data/simnodes/simnodes_%s.blend", TLENDER_SOURCE_DIR, tags[k]);
        static Scene s;
        scene_init_empty(&s);
        BlendImport imp;
        BlendImportOptions opt;
        blend_import_options_default(&opt);
        bool ok = blend_import_file(&s, bp, &opt, &imp, err, sizeof err);
        CHECK(ok, "%s: importar: %s", tags[k], err);
        const NodeTree* it = NULL;
        for (int i = 0; ok && i < s.material_count; i++)
            if (strcmp(s.materials[i].name, "SimNodes") == 0) it = s.materials[i].tree;
        int ib = sim_find(it, NODE_TEX_BRICK), im = sim_find(it, NODE_TEX_MAGIC), ia = sim_find(it, NODE_ATTRIBUTE),
            ic = sim_find(it, NODE_COLOR_ATTRIBUTE);
        CHECK(ib >= 0 && it->nodes[ib].prop[0] + 1 == 3 && it->nodes[ib].prop[1] + 1 == 4 && fabsf(it->nodes[ib].in[10][0] - 0.3f) < 1e-5f &&
                  fabsf(it->nodes[ib].in[11][0] - 0.6f) < 1e-5f && fabsf(it->nodes[ib].in[4][0] - 7.0f) < 1e-5f,
              "%s: Tijolos (frequências 3 e 4, deslocamento 0,3, achatamento 0,6, escala 7)", tags[k]);
        CHECK(im >= 0 && it->nodes[im].prop[0] == 5 && fabsf(it->nodes[im].in[2][0] - 2.5f) < 1e-5f, "%s: Mágica (profundidade 5, distorção 2,5)", tags[k]);
        CHECK(ia >= 0 && ic >= 0 && strcmp(it->nodes[ia].image, "wetness") == 0 && strcmp(it->nodes[ic].image, "Col") == 0,
              "%s: Atributo \"wetness\" e Atributo de cor \"Col\"", tags[k]);
        CHECK(ok && imp.ignored_nodes == 0, "%s: nenhum node ignorado (%d)", tags[k], ok ? imp.ignored_nodes : -1);
        if (ok) blend_import_free(&imp);
        // export (every version) and read back
        static const int targets[] = { 400, 402, 405, 500, 501, 503 };
        for (int tv = 0; ok && it && k == 1 && tv < 6; tv++) {
            BlendExportOptions eo;
            blend_export_options_default(&eo);
            eo.target_version = targets[tv];
            BlendExportReport rep;
            char xp[64];
            snprintf(xp, sizeof xp, "tlender_test_simnodes_%d.blend", targets[tv]);
            bool ex = blend_export_file(&s, xp, &eo, &rep, err, sizeof err);
            static Scene r;
            scene_init_empty(&r);
            BlendImport ri;
            bool rd = ex && blend_import_file(&r, xp, &opt, &ri, err, sizeof err);
            const NodeTree* rt = NULL;
            for (int i = 0; rd && i < r.material_count; i++)
                if (strcmp(r.materials[i].name, "SimNodes") == 0) rt = r.materials[i].tree;
            int rb = sim_find(rt, NODE_TEX_BRICK), rm = sim_find(rt, NODE_TEX_MAGIC), ra = sim_find(rt, NODE_ATTRIBUTE);
            CHECK(rb >= 0 && rm >= 0 && ra >= 0 && rt->nodes[rb].prop[0] == 2 && rt->nodes[rb].prop[1] == 3 &&
                      fabsf(rt->nodes[rb].in[10][0] - 0.3f) < 1e-5f && rt->nodes[rm].prop[0] == 5 && strcmp(rt->nodes[ra].image, "wetness") == 0,
                  "exportar para o Blender %d e ler de volta (%s)", targets[tv], ex ? "ok" : err);
            if (rd) blend_import_free(&ri);
            scene_clear(&r);
            if (!getenv("TLENDER_SIMNODES_KEEP")) remove(xp);
        }
        scene_clear(&s);
    }
}

// --- A contact sheet of every node (tlender_tests simnodes-png [spp]): simnodes_shaders.png (a sphere on a slab of each
// shader under a sun and a sky), simnodes_textures.png (each texture's first output on a plane) ---

static void simnodes_sheet(const char* path, const int* types, int n, bool shaders, int spp) {
    int tile = 220, cols = 4, rows = (n + cols - 1) / cols;
    int W = tile * cols, H = tile * rows;
    uint8_t* sheet = calloc((size_t)W * H * 4, 1);
    for (int i = 0; i < n; i++) {
        static Scene s;
        empty_scene(&s);
        s.render.world_color[0] = 0.35f, s.render.world_color[1] = 0.45f, s.render.world_color[2] = 0.6f;
        int m = mat_new(&s, "sim");
        sim_tree(s.materials[m].tree, types[i]);
        RenderCamera cam;
        if (shaders) {
            int sp = scene_add_primitive(&s, PRIM_UV_SPHERE, v3(0, 0, 0.9f));
            int pl = scene_add_primitive(&s, PRIM_PLANE, v3(0, 0, -0.1f));
            s.objects[pl].scale = v3(2.0f, 2.0f, 1.0f);
            mesh_set_smooth(&s.meshes[s.objects[sp].mesh], true);
            object_set_material(&s.objects[sp], m);
            object_set_material(&s.objects[pl], m);
            int sun = scene_add_light(&s, v3(0, 0, 5));
            s.objects[sun].light_type = LIGHT_SUN;
            s.objects[sun].light_power_w = 3.5f;
            s.objects[sun].rot = v3(0.7f, 0.0f, 0.9f);
            int ci = scene_add_camera(&s, v3(0.0f, -5.2f, 2.6f), v3(TL_DEG2RAD(66.0f), 0, 0));
            s.objects[ci].cam_lens_mm = 50.0f;
            scene_evaluate(&s, -1);
            render_camera_from_scene(&s, ci, tile, tile, &cam);
        } else {
            int pl = scene_add_primitive(&s, PRIM_PLANE, v3(0, 0, 0));
            object_set_material(&s.objects[pl], m);
            scene_evaluate(&s, -1);
            cam = cam_down(v3(0, 0, 3), 1.0f, tile, tile);
        }
        float* img = g_gpu_ok ? gpu_image(&s, &cam, spp, NULL) : cpu_image(&s, &cam, spp);
        if (img) {
            uint8_t* rgba = malloc((size_t)4 * tile * tile);
            render_tonemap_image(img, tile, tile, 0.0f, VIEW_STANDARD, rgba);
            int x0 = (i % cols) * tile, y0 = (i / cols) * tile;
            for (int y = 0; y < tile; y++) memcpy(sheet + ((size_t)(y0 + y) * W + x0) * 4, rgba + (size_t)y * tile * 4, (size_t)tile * 4);
            free(rgba);
        }
        free(img);
        printf("  %s\n", node_def(types[i])->idname);
        scene_clear(&s);
    }
    png_write_rgba(path, sheet, W, H);
    printf("%s (%d x %d)\n", path, W, H);
    free(sheet);
}

static int simnodes_png(int spp) {
    char err[256] = "";
    g_gpu_ok = test_gpu_device(err, sizeof err);
    int shaders[SIM_NSHADERS + 1];
    for (int i = 0; i < SIM_NSHADERS; i++) shaders[i] = SIM_SHADERS[i];
    simnodes_sheet("simnodes_shaders.png", shaders, SIM_NSHADERS, true, spp);
    simnodes_sheet("simnodes_textures.png", SIM_TEXTURES, SIM_NTEX, false, spp > 16 ? 16 : spp);
    if (g_gpu_ok) gpu_device_destroy(&g_gpu);
    g_gpu_ok = false;
    return 0;
}

// A scene for the app (tlender_tests simnodes-scene <file>): a sphere per material preset of the new groups in a grid,
// and a ground of mud whose wetness is a mesh attribute (wet in the middle, dry at the edges) read by an Attribute node.
static int simnodes_scene(const char* path) {
    static Scene s;
    scene_init_default(&s);
    for (int i = s.object_count - 1; i >= 0; i--) // keep the camera and the light
        if (s.objects[i].type == OBJ_MESH) s.objects[i].selected = true;
        else s.objects[i].selected = false;
    int freed[8];
    scene_delete_selected(&s, freed, 8);
    int n = 0;
    for (int p = MATPRESET_OCEAN; p < MATPRESET_COUNT; p++, n++) {
        int sp = scene_add_primitive(&s, PRIM_UV_SPHERE, v3(-6.0f + 2.4f * (float)(n % 6), -3.0f + 2.4f * (float)(n / 6), 1.0f));
        mesh_set_smooth(&s.meshes[s.objects[sp].mesh], true);
        int m = scene_add_material_preset(&s, p);
        object_set_material(&s.objects[sp], m);
        snprintf(s.objects[sp].name, sizeof s.objects[sp].name, "%s", material_preset_name(p));
    }
    int gr = scene_add_primitive(&s, PRIM_PLANE, v3(0, 0, 0)); // made a 48 x 48 grid (the attribute varies over it)
    s.objects[gr].scale = v3(9.0f, 7.0f, 1.0f);
    Mesh* gm = &s.meshes[s.objects[gr].mesh];
    mesh_reset(gm);
    for (int y = 0; y <= 48; y++)
        for (int x = 0; x <= 48; x++) mesh_add_vert(gm, v3(-1.0f + (float)x / 24.0f, -1.0f + (float)y / 24.0f, 0.0f));
    for (int y = 0; y < 48; y++)
        for (int x = 0; x < 48; x++) {
            uint32_t q[4] = { (uint32_t)(y * 49 + x), (uint32_t)(y * 49 + x + 1), (uint32_t)((y + 1) * 49 + x + 1), (uint32_t)((y + 1) * 49 + x) };
            float uv[4][2] = { { x / 48.0f, y / 48.0f }, { (x + 1) / 48.0f, y / 48.0f }, { (x + 1) / 48.0f, (y + 1) / 48.0f }, { x / 48.0f, (y + 1) / 48.0f } };
            mesh_add_face_uv(gm, q, (const float (*)[2])uv, 4);
        }
    mesh_rebuild(gm);
    float* w = mesh_attr_ensure(gm, "wetness", MESH_ATTR_POINT, 1, false);
    for (uint32_t v = 0; w && v < gm->vert_count; v++) {
        float r = sqrtf(gm->co[v].x * gm->co[v].x + gm->co[v].y * gm->co[v].y);
        w[v] = r < 0.3f ? 1.0f : r > 0.9f ? 0.0f : 1.0f - (r - 0.3f) / 0.6f;
    }
    float* col = mesh_attr_ensure(gm, "Col", MESH_ATTR_CORNER, 4, true); // for Solid > Color > Attribute
    for (uint32_t l = 0; col && l < gm->loop_count; l++) {
        vec3 p = gm->co[gm->loops[l]];
        col[l * 4 + 0] = 0.5f + 0.5f * p.x, col[l * 4 + 1] = 0.5f + 0.5f * p.y, col[l * 4 + 2] = w ? w[gm->loops[l]] : 0.0f;
        col[l * 4 + 3] = 1.0f;
    }
    int m = mat_new(&s, "Lama molhada pela simulação");
    NodeTree* t = s.materials[m].tree;
    int at = nodetree_add_node(t, NODE_ATTRIBUTE, -300, 0), mud = nodetree_add_node(t, NODE_SIM_MUD, 0, 0),
        o = nodetree_add_node(t, NODE_OUTPUT_MATERIAL, 300, 0);
    snprintf(t->nodes[at].image, sizeof t->nodes[at].image, "%s", "wetness");
    nlink(t, at, 2, mud, 1);
    nlink(t, mud, 0, o, 0);
    object_set_material(&s.objects[gr], m);
    snprintf(s.objects[gr].name, sizeof s.objects[gr].name, "%s", "Chão de lama");
    scene_evaluate(&s, -1);
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    bool ok = scene_save_file(&s, &v, path, err, sizeof err);
    printf("%s: %s\n", path, ok ? "ok" : err);
    scene_clear(&s);
    return ok ? 0 : 1;
}

static void test_simnodes_all(void) {
    test_simnodes_defs();
    test_simnodes_compile();
    test_simnodes_textures();
    test_simnodes_attr_data();
    test_simnodes_files();
}

static void test_simnodes_gpu(void) {
    test_simnodes_cycles();
    test_simnodes_attr_render();
    test_simnodes_render();
    test_simnodes_energy();
    test_simnodes_wetness();
}

static int test_simnodes_main(void) {
    test_simnodes_all();
    char err[256] = "";
    g_gpu_ok = test_gpu_device(err, sizeof err);
    if (!g_gpu_ok) printf("  (sem GPU: %s)\n", err);
    test_simnodes_gpu();
    if (g_gpu_ok) {
        gpu_device_destroy(&g_gpu);
        g_gpu_ok = false;
    }
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
