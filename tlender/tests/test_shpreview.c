// Shading previews (session K of wave 0.07): one node output into several inputs (the editor, the compiler, the file,
// undo, the clipboard), the node previews' kinds (a flat image, a sphere, a box, a panorama) and Material Preview's
// materials (matpreview.h: the output of the material's tree) against the path tracer. Included by test_core.c after
// test_shading.c (mat_new, nadd, nlink, cam_down, cpu_image...).
#include "clipboard.h"
#include "matpreview.h"
#include "node_preview.h"
#include "node_wrangler.h"
#include "world.h"

// The color a preview of (node, sock) shows at the plane point (x, y) (the flat image's evaluation).
static void shp_eval(const NodeTree* t, int node, int sock, float x, float y, float rgb[3]) {
    RenderShaderEval* e = render_shader_eval_new(t, RSE_PREVIEW, node, sock, mat4_identity(), v3(-1, -1, -1), v3(1, 1, 1));
    rgb[0] = rgb[1] = rgb[2] = -1.0f;
    if (!e) return;
    render_shader_eval_shade(e, v3(x, y, 0.0f), v3(0, 0, 1), v3(0, 0, 1), 0.5f + 0.5f * x, 0.5f + 0.5f * y, rgb);
    render_shader_eval_free(e);
}

// Every node type with a value output: that output into three inputs of two Math nodes (one adds it to 0, the other
// adds it to itself); each consumer must see the value (the second exactly twice the first).
static void test_shp_multilink_types(void) {
    printf("shpreview: uma saída em várias entradas, em cada tipo de node\n");
    const NodeDef* defs[NODE_TYPE_COUNT];
    int count = node_def_list(defs, NODE_TYPE_COUNT), tested = 0, bad = 0;
    static const float pts[3][2] = { { 0.31f, -0.22f }, { -0.57f, 0.44f }, { 0.05f, 0.83f } };
    for (int i = 0; i < count; i++) {
        const NodeDef* d = defs[i];
        if (d->type >= CMP_NODE_FIRST || d->nout == 0) continue;
        static NodeTree t;
        nodetree_init(&t);
        int n = nadd(&t, d->type);
        if (n < 0) continue;
        int o = node_preview_socket(&t.nodes[n]);
        if (o < 0 || d->out[o].type == SOCK_SHADER) continue;
        int a = nadd(&t, NODE_MATH), b = nadd(&t, NODE_MATH);
        t.nodes[a].prop[0] = t.nodes[b].prop[0] = MATH_ADD;
        t.nodes[a].in[1][0] = 0.0f;
        bool l1 = nodetree_link(&t, n, o, a, 0), l2 = nodetree_link(&t, n, o, b, 0), l3 = nodetree_link(&t, n, o, b, 1);
        int from_n = 0;
        for (int l = 0; l < t.link_count; l++) from_n += t.links[l].from == n && t.links[l].from_sock == o;
        bool ok = l1 && l2 && l3 && from_n == 3;
        for (int p = 0; p < 3 && ok; p++) {
            float va[3], vb[3];
            shp_eval(&t, a, 0, pts[p][0], pts[p][1], va);
            shp_eval(&t, b, 0, pts[p][0], pts[p][1], vb);
            // one link only: the same value as through the first consumer
            static NodeTree one;
            nodetree_init(&one);
            int n1 = nadd(&one, d->type), a1 = nadd(&one, NODE_MATH);
            one.nodes[n1] = t.nodes[n];
            one.nodes[a1] = t.nodes[a];
            nodetree_link(&one, n1, o, a1, 0);
            float v1[3];
            shp_eval(&one, a1, 0, pts[p][0], pts[p][1], v1);
            float twice = 2.0f * va[0];
            ok = va[0] >= 0.0f && fabsf(va[0] - v1[0]) <= 1e-4f + 1e-4f * fabsf(v1[0]) &&
                 (va[0] <= 0.0f || fabsf(vb[0] - twice) <= 1e-3f + 1e-3f * fabsf(twice));
            if (!ok) printf("  %s: %.5f %.5f (sozinho %.5f)\n", d->idname, va[0], vb[0], v1[0]);
        }
        tested++;
        bad += !ok;
        CHECK(ok, "%s: a saída %s em três entradas (%d ligações dela)", d->idname, d->out[o].name, from_n);
    }
    printf("  %d tipos testados, %d com problema\n", tested, bad);
}


// --- One output into three inputs: made, compiled, saved, undone, pasted ---

static int shp_count_from(const NodeTree* t, int node, int sock) {
    int n = 0;
    for (int l = 0; l < t->link_count; l++) n += t->links[l].from == node && t->links[l].from_sock == sock;
    return n;
}

// RGB -> Diffuse Color, Emission Color and Glossy Color (nodes 1, 2, 3); the three shaders added up into the output.
static int shp_three_links(NodeTree* t, int* rgb) {
    nodetree_init(t);
    int c = nadd(t, NODE_RGB), df = nadd(t, NODE_BSDF_DIFFUSE), em = nadd(t, NODE_EMISSION), gl = nadd(t, NODE_BSDF_GLOSSY);
    int a1 = nadd(t, NODE_ADD_SHADER), a2 = nadd(t, NODE_ADD_SHADER), o = nadd(t, NODE_OUTPUT_MATERIAL);
    t->nodes[c].value[0] = 0.2f, t->nodes[c].value[1] = 0.45f, t->nodes[c].value[2] = 0.7f;
    nlink(t, c, 0, df, 0);
    nlink(t, c, 0, em, 0);
    nlink(t, c, 0, gl, 0);
    nlink(t, df, 0, a1, 0);
    nlink(t, em, 0, a1, 1);
    nlink(t, a1, 0, a2, 0);
    nlink(t, gl, 0, a2, 1);
    nlink(t, a2, 0, o, 0);
    *rgb = c;
    return o;
}

static void test_shp_three_links(void) {
    printf("shpreview: uma saída em três entradas (arquivo, desfazer, colar, render)\n");
    static Scene s, r;
    empty_scene(&s);
    int sp = scene_add_primitive(&s, PRIM_UV_SPHERE, v3(0, 0, 0));
    int m = mat_new(&s, "TresLigacoes");
    int rgb;
    shp_three_links(s.materials[m].tree, &rgb);
    object_set_material(&s.objects[sp], m);
    NodeTree* t = s.materials[m].tree;
    CHECK(shp_count_from(t, rgb, 0) == 3, "a saída Cor do RGB em três entradas (%d)", shp_count_from(t, rgb, 0));
    // the compiled program reads it three times: the closure has the diffuse, the glossy and the emission of the color
    MatPreviewBlock b;
    bool built = matpreview_build(&s, &b);
    CHECK(built, "bloco da Prévia montado");
    if (built) {
        MatPreviewEnv env = { { 0.0f, 0.0f, 0.0f } }; // black: only the emission
        float c[3], alpha;
        matpreview_shade_cpu(&b, &env, m, sp, v3(0, 0, 1), v3(0, 0, 1), v3(0, 0, 1), v3(0, 0, 1), 0.5f, 0.5f, v3(1, 0, 0),
                             v3(0, 1, 0), c, &alpha);
        CHECK(fabsf(c[0] - 0.2f) < 1e-4f && fabsf(c[1] - 0.45f) < 1e-4f && fabsf(c[2] - 0.7f) < 1e-4f,
              "emissão = a cor (%.3f %.3f %.3f)", c[0], c[1], c[2]);
        MatPreviewEnv white = { { 1.0f, 1.0f, 1.0f } };
        float w[3];
        matpreview_shade_cpu(&b, &white, m, sp, v3(0, 0, 1), v3(0, 0, 1), v3(0, 0, 1), v3(0, 0, 1), 0.5f, 0.5f, v3(1, 0, 0),
                             v3(0, 1, 0), w, &alpha);
        // under a white world: emission + diffuse (the color) + glossy (the color)
        CHECK(fabsf(w[0] - 3.0f * 0.2f) < 0.03f && fabsf(w[2] - 3.0f * 0.7f) < 0.06f, "num mundo branco, 3x a cor (%.3f %.3f %.3f)",
              w[0], w[1], w[2]);
        matpreview_free(&b);
    }
    // .tlend round trip
    char err[256] = "";
    const char* path = "tlender_test_shpreview.tlend";
    static View3D view;
    view3d_init(&view);
    bool saved = scene_save_file(&s, &view, path, err, sizeof err);
    bool loaded = saved && scene_load_file(&r, NULL, path, err, sizeof err);
    int mr = -1;
    for (int i = 0; loaded && i < r.material_count; i++)
        if (strcmp(r.materials[i].name, "TresLigacoes") == 0) mr = i;
    CHECK(mr >= 0 && r.materials[mr].tree->link_count == t->link_count && shp_count_from(r.materials[mr].tree, rgb, 0) == 3,
          ".tlend: as três ligações da saída voltam %s", err);
    if (loaded) scene_clear(&r);
    tl_remove_file(path);
    // undo: the packed tree (UndoState) restores them
    void* packed = nodetree_pack(t);
    nodetree_unlink_input(t, 3, 0); // the glossy's color
    CHECK(shp_count_from(t, rgb, 0) == 2, "uma das três removida");
    nodetree_unpack(packed, t);
    free(packed);
    CHECK(shp_count_from(t, rgb, 0) == 3, "desfazer: as três de volta");
    // the clipboard: copy everything, paste, the copy keeps its three links too
    for (int i = 0; i < t->node_count; i++) t->nodes[i].selected = true;
    int copied = clipboard_nodes_copy(t);
    int before = t->node_count;
    for (int i = 0; i < t->node_count; i++) t->nodes[i].selected = false;
    int pasted = clipboard_nodes_paste(t, 400.0f, 0.0f);
    int rgb2 = -1;
    for (int i = before; i < t->node_count; i++)
        if (t->nodes[i].type == NODE_RGB) rgb2 = i;
    CHECK(copied == 7 && pasted == 7 && rgb2 >= 0 && shp_count_from(t, rgb2, 0) == 3,
          "colar: o RGB colado também com três ligações (%d copiados, %d colados)", copied, pasted);
    // Lazy Connect from the same output into a fourth input (a node with a free color)
    int tr = nadd(t, NODE_BSDF_TRANSLUCENT);
    CHECK(nw_lazy_connect(t, rgb, tr) && shp_count_from(t, rgb, 0) == 4, "Lazy Connect: uma quarta ligação da mesma saída");
    scene_clear(&s);
}

// --- Node previews: what each kind of node shows ---

static void test_shp_preview_kinds(void) {
    printf("shpreview: as miniaturas dos nodes (imagem 2D, esfera, caixa, panorama)\n");
    static NodeTree t;
    nodetree_init(&t);
    int img = nadd(&t, NODE_TEX_IMAGE), noise = nadd(&t, NODE_TEX_NOISE), ramp = nadd(&t, NODE_COLOR_RAMP);
    int val = nadd(&t, NODE_VALUE), map = nadd(&t, NODE_MAPPING), checker = nadd(&t, NODE_TEX_CHECKER);
    int pr = nadd(&t, NODE_BSDF_PRINCIPLED), df = nadd(&t, NODE_BSDF_DIFFUSE), gl = nadd(&t, NODE_BSDF_GLOSSY);
    int mix = nadd(&t, NODE_MIX_SHADER), pv = nadd(&t, NODE_PRINCIPLED_VOLUME), ab = nadd(&t, NODE_VOLUME_ABSORPTION);
    int sc = nadd(&t, NODE_VOLUME_SCATTER), fire = nadd(&t, NODE_VOLUME_FIRE), vmix = nadd(&t, NODE_MIX_SHADER);
    int out = nadd(&t, NODE_OUTPUT_MATERIAL);
    nlink(&t, df, 0, mix, 1);
    nlink(&t, gl, 0, mix, 2);
    nlink(&t, ab, 0, vmix, 1);
    nlink(&t, sc, 0, vmix, 2);
    nlink(&t, mix, 0, out, 0);
    nlink(&t, vmix, 0, out, 1);
    const struct {
        int node, kind;
        const char* what;
    } cases[] = {
        { img, NODE_PREVIEW_KIND_IMAGE, "Textura de imagem" },
        { noise, NODE_PREVIEW_KIND_IMAGE, "Textura de ruído" },
        { ramp, NODE_PREVIEW_KIND_IMAGE, "Rampa de cor" },
        { val, NODE_PREVIEW_KIND_IMAGE, "Valor" },
        { map, NODE_PREVIEW_KIND_IMAGE, "Mapeamento" },
        { checker, NODE_PREVIEW_KIND_IMAGE, "Xadrez" },
        { pr, NODE_PREVIEW_KIND_SPHERE, "BSDF Principled" },
        { df, NODE_PREVIEW_KIND_SPHERE, "BSDF Difuso" },
        { mix, NODE_PREVIEW_KIND_SPHERE, "Misturar shader (superfícies)" },
        { pv, NODE_PREVIEW_KIND_BOX, "Volume Principled" },
        { ab, NODE_PREVIEW_KIND_BOX, "Absorção de volume" },
        { sc, NODE_PREVIEW_KIND_BOX, "Espalhamento de volume" },
        { fire, NODE_PREVIEW_KIND_BOX, "Fogo" },
        { vmix, NODE_PREVIEW_KIND_BOX, "Misturar shader (volumes)" },
        { out, NODE_PREVIEW_KIND_NONE, "Saída do material" },
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        int k = node_preview_kind(&t, cases[i].node, NODE_PREVIEW_SPHERE);
        CHECK(k == cases[i].kind, "%s: tipo %d (esperado %d)", cases[i].what, k, cases[i].kind);
    }
    CHECK(node_preview_kind(&t, pr, NODE_PREVIEW_PLANE) == NODE_PREVIEW_KIND_PLANE &&
              node_preview_kind(&t, noise, NODE_PREVIEW_PLANE) == NODE_PREVIEW_KIND_IMAGE &&
              node_preview_kind(&t, pv, NODE_PREVIEW_PLANE) == NODE_PREVIEW_KIND_BOX,
          "a forma Plano só muda os shaders de superfície");
    enum { N = 48 };
    static uint8_t a[N * N * 4];
    // a texture: an opaque flat image that varies over the plane
    t.nodes[checker].in[3][0] = 2.0f;
    bool ok = node_preview_render(&t, checker, NODE_PREVIEW_SPHERE, N, a);
    int opaque = 0, lo = 255, hi = 0;
    for (int p = 0; p < N * N; p++) {
        opaque += a[p * 4 + 3] == 255;
        lo = a[p * 4] < lo ? a[p * 4] : lo;
        hi = a[p * 4] > hi ? a[p * 4] : hi;
    }
    CHECK(ok && opaque == N * N && hi - lo > 60, "Xadrez: imagem plana opaca com as casas (%d pixels opacos, %d..%d)", opaque, lo, hi);
    // a surface shader: the sphere (transparent corners, an opaque middle)
    ok = node_preview_render(&t, pr, NODE_PREVIEW_SPHERE, N, a);
    CHECK(ok && a[3] == 0 && a[((N / 2) * N + N / 2) * 4 + 3] == 255, "Principled: a esfera (cantos transparentes)");
    // a volume: the box, opaque, an emissive volume brighter in the middle than the background in the corner
    t.nodes[pv].in[nw_input(NODE_PRINCIPLED_VOLUME, "Emission Strength")][0] = 3.0f;
    ok = node_preview_render(&t, pv, NODE_PREVIEW_SPHERE, N, a);
    int mid = a[((N / 2) * N + N / 2) * 4], corner = a[0];
    CHECK(ok && a[3] == 255 && mid > corner + 60, "Volume Principled: a caixa com o volume (meio %d, canto %d)", mid, corner);
    // a World tree: the panorama (dark above and below, a gradient sky)
    static NodeTree w;
    nodetree_init(&w);
    int tc = nadd(&w, NODE_TEX_COORD), gr = nadd(&w, NODE_TEX_GRADIENT), bg = nadd(&w, NODE_BACKGROUND), wo = nadd(&w, NODE_OUTPUT_WORLD);
    nlink(&w, tc, 0, gr, 0);
    nlink(&w, gr, 0, bg, 0);
    nlink(&w, bg, 0, wo, 0);
    CHECK(node_preview_kind(&w, bg, NODE_PREVIEW_SPHERE) == NODE_PREVIEW_KIND_WORLD &&
              node_preview_kind(&w, gr, NODE_PREVIEW_SPHERE) == NODE_PREVIEW_KIND_WORLD,
          "nodes do Mundo: panorama");
    ok = node_preview_render(&w, bg, NODE_PREVIEW_SPHERE, N, a);
    // the gradient on the direction's x: dark behind (the edges), bright toward +X (the middle); dark bands above and below
    int left = a[((N / 2) * N + 1) * 4], ahead = a[((N / 2) * N + N / 2) * 4], top = a[(2 * N + N / 2) * 4];
    CHECK(ok && ahead > left + 100 && top < 100, "Fundo: o panorama varia com a direção (borda %d, meio %d, faixa escura %d)", left, ahead, top);
}

// --- Material Preview against the path tracer: the mean color of each material's sphere ---

enum { SHP_PRINCIPLED, SHP_MIX, SHP_NOISE_RAMP, SHP_EMISSION, SHP_GLASS, SHP_METAL, SHP_ALPHA, SHP_CHECKER, SHP_NCASES };
static const char* const SHP_NAMES[SHP_NCASES] = { "Principled", "Misturar shader", "Ruído > Rampa de cor", "Emissão + Difuso",
                                                   "Vidro", "Metal", "Transparência 50%", "Xadrez (objeto)" };

static void shp_material(NodeTree* t, int kind) {
    nodetree_init(t);
    int o = nadd(t, NODE_OUTPUT_MATERIAL);
    switch (kind) {
    case SHP_PRINCIPLED:
    case SHP_METAL: {
        int p = nadd(t, NODE_BSDF_PRINCIPLED);
        if (kind == SHP_PRINCIPLED) {
            nset(t, p, 0, 0.8f, 0.3f, 0.1f);
        } else {
            nset(t, p, 0, 0.9f, 0.6f, 0.2f);
            t->nodes[p].in[nw_input(NODE_BSDF_PRINCIPLED, "Metallic")][0] = 1.0f;
            t->nodes[p].in[nw_input(NODE_BSDF_PRINCIPLED, "Roughness")][0] = 0.3f;
        }
        nlink(t, p, 0, o, 0);
        break;
    }
    case SHP_MIX: {
        int d = nadd(t, NODE_BSDF_DIFFUSE), g = nadd(t, NODE_BSDF_GLOSSY), m = nadd(t, NODE_MIX_SHADER);
        nset(t, d, 0, 0.2f, 0.6f, 0.9f);
        nset(t, g, 0, 0.9f, 0.9f, 0.9f);
        t->nodes[g].in[1][0] = 0.3f;
        t->nodes[m].in[0][0] = 0.35f;
        nlink(t, d, 0, m, 1);
        nlink(t, g, 0, m, 2);
        nlink(t, m, 0, o, 0);
        break;
    }
    case SHP_NOISE_RAMP: {
        int n = nadd(t, NODE_TEX_NOISE), r = nadd(t, NODE_COLOR_RAMP), d = nadd(t, NODE_BSDF_DIFFUSE);
        nlink(t, n, 0, r, 0);
        nlink(t, r, 0, d, 0);
        nlink(t, d, 0, o, 0);
        break;
    }
    case SHP_EMISSION: {
        int e = nadd(t, NODE_EMISSION), d = nadd(t, NODE_BSDF_DIFFUSE), a = nadd(t, NODE_ADD_SHADER);
        nset(t, e, 0, 1.0f, 0.5f, 0.2f);
        t->nodes[e].in[1][0] = 2.0f;
        nset(t, d, 0, 0.5f, 0.5f, 0.5f);
        nlink(t, e, 0, a, 0);
        nlink(t, d, 0, a, 1);
        nlink(t, a, 0, o, 0);
        break;
    }
    case SHP_GLASS: {
        int g = nadd(t, NODE_BSDF_GLASS);
        nset(t, g, 0, 1.0f, 1.0f, 1.0f);
        t->nodes[g].in[1][0] = 0.0f;
        nlink(t, g, 0, o, 0);
        break;
    }
    case SHP_ALPHA: {
        int tr = nadd(t, NODE_BSDF_TRANSPARENT), d = nadd(t, NODE_BSDF_DIFFUSE), m = nadd(t, NODE_MIX_SHADER);
        nset(t, d, 0, 0.9f, 0.1f, 0.1f);
        t->nodes[m].in[0][0] = 0.5f;
        nlink(t, tr, 0, m, 1);
        nlink(t, d, 0, m, 2);
        nlink(t, m, 0, o, 0);
        break;
    }
    case SHP_CHECKER: {
        int tc = nadd(t, NODE_TEX_COORD), c = nadd(t, NODE_TEX_CHECKER), d = nadd(t, NODE_BSDF_DIFFUSE);
        t->nodes[c].in[3][0] = 3.0f;
        nset(t, c, 1, 0.9f, 0.8f, 0.1f);
        nset(t, c, 2, 0.1f, 0.2f, 0.7f);
        nlink(t, tc, nw_output(NODE_TEX_COORD, "Object"), c, 0);
        nlink(t, c, 0, d, 0);
        nlink(t, d, 0, o, 0);
        break;
    }
    default: break;
    }
}

// The sphere's pixels away from its silhouette (the mesh's facets there differ from the analytic sphere).
#define SHP_PX 48
#define SHP_HALF 1.2f
static bool shp_inside(int x, int y, float* px, float* py) {
    *px = ((float)x + 0.5f) / SHP_PX * 2.0f * SHP_HALF - SHP_HALF;
    *py = SHP_HALF - ((float)y + 0.5f) / SHP_PX * 2.0f * SHP_HALF;
    return *px * *px + *py * *py < 0.8f * 0.8f;
}

static void test_shp_matpreview_vs_render(void) {
    printf("shpreview: Prévia do material x path tracer (cor média de cada material numa esfera, mundo uniforme)\n");
    const float W[3] = { 0.5f, 0.6f, 0.7f };
    for (int kind = 0; kind < SHP_NCASES; kind++) {
        static Scene s;
        empty_scene(&s);
        world_set_color(&s.world, &s.render, W, 1.0f);
        s.render.world_color[0] = W[0], s.render.world_color[1] = W[1], s.render.world_color[2] = W[2];
        s.render.world_strength = 1.0f;
        bool plane = kind == SHP_ALPHA; // one layer (a sphere shows its far side through itself in the render)
        int sp = scene_add_primitive(&s, plane ? PRIM_PLANE : PRIM_UV_SPHERE, v3(0, 0, 0));
        mesh_set_smooth(&s.meshes[s.objects[sp].mesh], true);
        int m = mat_new(&s, SHP_NAMES[kind]);
        shp_material(s.materials[m].tree, kind);
        object_set_material(&s.objects[sp], m);
        scene_evaluate(&s, -1);
        RenderCamera cam = cam_down(v3(0, 0, 3), SHP_HALF, SHP_PX, SHP_PX);
        float* img = cpu_image(&s, &cam, 128);
        MatPreviewBlock b;
        bool built = matpreview_build(&s, &b);
        double rs[3] = { 0, 0, 0 }, ps[3] = { 0, 0, 0 };
        int n = 0;
        MatPreviewEnv env = { { W[0], W[1], W[2] } };
        for (int y = 0; built && img && y < SHP_PX; y++)
            for (int x = 0; x < SHP_PX; x++) {
                float fx, fy;
                if (!shp_inside(x, y, &fx, &fy)) continue;
                vec3 P = v3(fx, fy, plane ? 0.0f : sqrtf(fmaxf(1.0f - fx * fx - fy * fy, 0.0f)));
                vec3 du = plane ? v3(1, 0, 0) : v3_norm(v3(-P.y, P.x, 0.0f)), dv = plane ? v3(0, 1, 0) : v3_cross(P, du);
                vec3 N = plane ? v3(0, 0, 1) : P;
                float u = atan2f(P.y, P.x) / (2.0f * TL_PI) + 0.5f, v = asinf(P.z) / TL_PI + 0.5f;
                float c[3], alpha;
                matpreview_shade_cpu(&b, &env, m, sp, P, N, N, v3(0, 0, 1), u, v, du, dv, c, &alpha);
                for (int k = 0; k < 3; k++) {
                    ps[k] += c[k] * alpha + W[k] * (1.0f - alpha); // the dithered transparency, averaged
                    rs[k] += img[((size_t)y * SHP_PX + x) * 3 + k];
                }
                n++;
            }
        bool ok = built && img && n > 0;
        double worst = 0.0;
        for (int k = 0; ok && k < 3; k++) {
            double ra = rs[k] / n, pa = ps[k] / n, d = fabs(ra - pa) / fmax(ra, 0.05);
            worst = fmax(worst, d);
        }
        CHECK(ok && worst < 0.06, "%s: render %.3f %.3f %.3f, prévia %.3f %.3f %.3f (pior %.1f%%)", SHP_NAMES[kind],
              n ? rs[0] / n : 0, n ? rs[1] / n : 0, n ? rs[2] / n : 0, n ? ps[0] / n : 0, n ? ps[1] / n : 0, n ? ps[2] / n : 0,
              worst * 100.0);
        if (getenv("TLENDER_SHP_VERBOSE") && n)
            printf("  %s: render %.4f %.4f %.4f, prévia %.4f %.4f %.4f (%.1f%%)\n", SHP_NAMES[kind], rs[0] / n, rs[1] / n,
                   rs[2] / n, ps[0] / n, ps[1] / n, ps[2] / n, worst * 100.0);
        free(img);
        if (built) matpreview_free(&b);
        scene_clear(&s);
    }
}

// The block: keys follow the materials and the objects, a plain Principled keeps its constants (no program), a
// material with nodes gets one, and its node groups.
static void test_shp_block(void) {
    printf("shpreview: o bloco de materiais da Prévia\n");
    static Scene s;
    empty_scene(&s);
    int sp = scene_add_primitive(&s, PRIM_UV_SPHERE, v3(0, 0, 0));
    int m0 = mat_new(&s, "Plain"), m1 = mat_new(&s, "Nodes"), m2 = mat_new(&s, "Volume");
    shp_material(s.materials[m0].tree, SHP_PRINCIPLED);
    shp_material(s.materials[m1].tree, SHP_NOISE_RAMP);
    NodeTree* vt = s.materials[m2].tree;
    nodetree_init(vt);
    nlink(vt, nadd(vt, NODE_PRINCIPLED_VOLUME), 0, nadd(vt, NODE_OUTPUT_MATERIAL), 1);
    object_set_material(&s.objects[sp], m1);
    MatPreviewBlock b;
    bool built = matpreview_build(&s, &b);
    CHECK(built && b.nmat == s.material_count && b.nobj == s.object_count, "um registro por material e por objeto");
    if (built) {
        CHECK((b.mat_flags[m0] & MATPREVIEW_SURFACE) && !(b.mat_flags[m0] & MATPREVIEW_PROGRAM), "Principled sozinho: as constantes");
        CHECK((b.mat_flags[m1] & MATPREVIEW_SURFACE) && (b.mat_flags[m1] & MATPREVIEW_PROGRAM), "com nodes: um programa");
        CHECK(!(b.mat_flags[m2] & MATPREVIEW_SURFACE), "só volume: sem superfície (desenhado pelo volume)");
        CHECK((b.node_groups & SVMG_NOISE) && (b.node_groups & SVMG_RAMP), "os grupos do ruído e da rampa (0x%x)", b.node_groups);
        CHECK(b.key == matpreview_materials_key(&s) && b.obj_key == matpreview_objects_key(&s), "chaves do bloco");
        uint64_t k0 = b.key, o0 = b.obj_key;
        s.objects[sp].loc.x += 1.0f;
        CHECK(matpreview_materials_key(&s) == k0 && matpreview_objects_key(&s) != o0, "mover um objeto: só os registros dos objetos");
        s.materials[m1].tree->nodes[1].x += 50.0f; // a node moved in the editor: nothing to rebuild
        CHECK(matpreview_materials_key(&s) == k0, "mover um node no editor não refaz o bloco");
        s.materials[m1].tree->nodes[1].in[nw_input(NODE_TEX_NOISE, "Scale")][0] = 9.0f; // the noise
        CHECK(matpreview_materials_key(&s) != k0, "mudar um valor refaz o bloco");
        matpreview_free(&b);
    }
    scene_clear(&s);
}

static void test_shpreview_all(void) {
    test_shp_multilink_types();
    test_shp_three_links();
    test_shp_preview_kinds();
    test_shp_block();
    test_shp_matpreview_vs_render();
}

static int test_shpreview_main(void) {
    test_shpreview_all();
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}

// A scene for the app (Material Preview and the node previews): one sphere per test material in a row, a bumped one, one
// with three links from the same output, and a cube of fog. tlender_tests shpreview-scene <file>
static int shpreview_scene(const char* path) {
    static Scene s;
    scene_init_empty(&s);
    for (int kind = 0; kind < SHP_NCASES + 2; kind++) {
        int sp = scene_add_primitive(&s, kind == SHP_ALPHA ? PRIM_PLANE : PRIM_UV_SPHERE, v3(-9.0f + 2.5f * (float)kind, 0, 0));
        if (sp < 0) continue;
        mesh_set_smooth(&s.meshes[s.objects[sp].mesh], true);
        const char* name = kind < SHP_NCASES ? SHP_NAMES[kind] : kind == SHP_NCASES ? "Relevo" : "Três ligações";
        int m = mat_new(&s, name);
        NodeTree* t = s.materials[m].tree;
        if (kind < SHP_NCASES) {
            shp_material(t, kind);
        } else if (kind == SHP_NCASES) { // Noise -> Bump -> Principled Normal, and the noise into the color too
            nodetree_init(t);
            int o = nadd(t, NODE_OUTPUT_MATERIAL), p = nadd(t, NODE_BSDF_PRINCIPLED), n = nadd(t, NODE_TEX_NOISE);
            int bp = nadd(t, NODE_BUMP);
            t->nodes[n].in[nw_input(NODE_TEX_NOISE, "Scale")][0] = 12.0f;
            nlink(t, n, 0, bp, nw_input(NODE_BUMP, "Height"));
            nlink(t, bp, 0, p, nw_input(NODE_BSDF_PRINCIPLED, "Normal"));
            nlink(t, n, 1, p, 0);
            nlink(t, p, 0, o, 0);
            t->nodes[o].x = 600, t->nodes[p].x = 300, t->nodes[bp].x = 50, t->nodes[n].x = -200;
        } else {
            int rgb;
            shp_three_links(t, &rgb);
        }
        // spread the nodes out for the editor: the output on the right, the others in columns to its left
        for (int i = 0; i < t->node_count && kind != SHP_NCASES; i++) {
            bool out = t->nodes[i].type == NODE_OUTPUT_MATERIAL;
            t->nodes[i].x = out ? 400.0f : (float)(i % 3) * -280.0f;
            t->nodes[i].y = out ? 0.0f : (float)(i / 3) * 380.0f;
        }
        object_set_material(&s.objects[sp], m);
        snprintf(s.objects[sp].name, sizeof s.objects[sp].name, "%s", name);
    }
    int cube = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 3.0f));
    if (cube >= 0) {
        int m = mat_new(&s, "Névoa");
        NodeTree* t = s.materials[m].tree;
        nodetree_init(t);
        int o = nadd(t, NODE_OUTPUT_MATERIAL), v = nadd(t, NODE_PRINCIPLED_VOLUME);
        nset(t, v, 0, 0.3f, 0.6f, 1.0f);
        nlink(t, v, 0, o, 1);
        t->nodes[o].x = 300.0f;
        object_set_material(&s.objects[cube], m);
    }
    scene_evaluate(&s, -1);
    static View3D view;
    view3d_init(&view);
    char err[256] = "";
    bool ok = scene_save_file(&s, &view, path, err, sizeof err);
    printf("%s %s %s\n", ok ? "gravado" : "falhou", path, err);
    scene_clear(&s);
    return ok ? 0 : 1;
}
