// (finite, energy at most 1 in a furnace, sampling agreeing with evaluation, against Cycles 5.1), the Hair Info and
// Particle Info nodes, the hair's material modes (the surface face's material, the surface color at the root with an
// image texture), the material presets and the CPU against the GPU. Included by test_core.c after test_hair.c.
#include "hair_shade.h"
#include "material_presets.h"
#include "particles.h"

// --- Nodes and compiler ---

static void test_hairshade_nodes(void) {
    printf("hairshade: nodes e compilador\n");
    static const char* const ids[] = { "ShaderNodeBsdfHairPrincipled", "ShaderNodeBsdfHair", "TlShaderNodeBsdfHairToon",
                                       "ShaderNodeHairInfo", "ShaderNodeParticleInfo" };
    static const int nin[] = { NIN_BSDF_HAIR_PRINCIPLED, NIN_BSDF_HAIR, NIN_BSDF_HAIR_TOON, 0, 0 };
    static const int nout[] = { 1, 1, 1, NOUT_HAIR_INFO, NOUT_PARTICLE_INFO };
    for (int i = 0; i < 5; i++) {
        const NodeDef* d = node_def_by_idname(ids[i]);
        CHECK(d && d->nin == nin[i] && d->nout == nout[i], "%s: %d entradas, %d saídas", ids[i], d ? d->nin : -1, d ? d->nout : -1);
    }
    Node n;
    node_init(&n, NODE_BSDF_HAIR_PRINCIPLED);
    CHECK(n.prop[0] == HAIR_MODEL_CHIANG && n.prop[1] == HAIR_PARAM_COLOR && fabsf(n.in[9][0] - 1.55f) < 1e-6f &&
              fabsf(n.in[10][0] - 0.0349066f) < 1e-6f,
          "padrões do Blender 5.1 (Chiang, coloração direta, IOR 1,55, deslocamento 2°)");
    CHECK(node_input_available(&n, 0) && !node_input_available(&n, 1) && !node_input_available(&n, 5) &&
              node_input_available(&n, 7) && !node_input_available(&n, 14),
          "entradas visíveis por parametrização e modelo (Chiang)");
    n.prop[0] = HAIR_MODEL_HUANG, n.prop[1] = HAIR_PARAM_MELANIN;
    CHECK(!node_input_available(&n, 0) && node_input_available(&n, 1) && node_input_available(&n, 5) &&
              !node_input_available(&n, 7) && node_input_available(&n, 14),
          "entradas visíveis (Huang, melanina)");
    // A hair material compiles to a program flagged as hair
    NodeTree* t = malloc(sizeof *t);
    nodetree_init(t);
    int h = nadd(t, NODE_BSDF_HAIR_PRINCIPLED), o = nadd(t, NODE_OUTPUT_MATERIAL);
    nlink(t, h, 0, o, 0);
    SvmCompiled c;
    svm_compile_material(t, &c, false);
    int flags;
    memcpy(&flags, &c.kmat[KMAT_FLAGS], sizeof flags);
    CHECK(c.ok && c.surface_entry >= 0 && (flags & KMAT_FLAG_HAIR), "Principled Hair: programa com KMAT_FLAG_HAIR");
    svm_compiled_free(&c);
    // Surface color variant of a plain Principled BSDF: a program that reads the hair info
    nodetree_default_material(t);
    svm_compile_material_surface_color(t, &c, NULL, NULL);
    bool reads = false;
    for (int i = c.surface_entry; c.surface_entry >= 0 && i < c.code_len; i++) reads |= c.code[i] == NODE_HAIR_INFO;
    CHECK(c.ok && c.surface_entry >= 0 && reads, "variante com a cor da superfície: lê Informações do hair");
    svm_compiled_free(&c);
    float k[3] = { 0, 0, 0 };
    bool has = svm_compile_base_color(t, &c, NULL, NULL, k);
    CHECK(has && c.surface_entry < 0 && fabsf(k[0] - 0.8f) < 1e-6f, "cor base constante sem programa (%.2f)", k[0]);
    svm_compiled_free(&c);
    free(t);
}

// --- Energy (the furnace of one fiber) ---

static void test_hairshade_energy(void) {
    printf("hairshade: energia dos BSDFs de hair (forno)\n");
    static const char* const names[] = { "Chiang", "Huang", "Hair reflexão", "Hair transmissão", "Toon" };
    vec3 views[3] = { v3(0, 0, 1), v3_norm(v3(0.5f, 0.3f, 1.0f)), v3_norm(v3(-0.7f, -0.2f, 0.4f)) };
    for (int model = 0; model < 5; model++) {
        float worst = 0.0f, worst_e = 0.0f, worst_s = 0.0f, gap = 0.0f, white = 1.0f;
        int bad = 0;
        for (int v = 0; v < 3; v++)
            for (int hi = 0; hi < 3; hi++) {
                HairBsdfTest t;
                memset(&t, 0, sizeof t);
                t.model = model;
                t.color[0] = t.color[1] = t.color[2] = 1.0f; // no absorption
                t.roughness = 0.3f, t.radial = 0.3f, t.coat = 0.0f, t.offset = 0.0349066f, t.ior = 1.55f, t.aspect = 1.0f;
                t.h = -0.6f + 0.6f * (float)hi;
                if (model == 2 || model == 3) t.roughness = 0.1f, t.radial = 1.0f, t.offset = 0.0f;
                float e[3], s[3];
                int nf = 0;
                if (!hair_bsdf_albedo(&t, views[v], model == 1 ? 6000 : 60000, e, s, &nf)) {
                    bad++;
                    continue;
                }
                bad += nf;
                // Huang's evaluation is stochastic and, like Cycles', its TRT integrates above its sampling: the
                // furnace is the sampled albedo (what BSDF sampling carries)
                worst = fmaxf(worst, model == 1 ? s[0] : fmaxf(e[0], s[0]));
                worst_e = fmaxf(worst_e, e[0]);
                worst_s = fmaxf(worst_s, s[0]);
                if (model == 0) white = fminf(white, e[0]);
                if (model == 0) gap = fmaxf(gap, fabsf(e[0] - s[0]));
            }
        float limit = model == 1 ? 1.05f : 1.03f; // Monte Carlo and Huang's stochastic estimate
        CHECK(bad == 0 && worst <= limit, "%s: finito e albedo <= 1 (máx. %.3f: avaliação %.3f, amostragem %.3f)", names[model], worst, worst_e,
              worst_s);
        if (model == 0) {
            CHECK(white > 0.85f, "Chiang sem absorção conserva a energia (mín. %.3f)", white);
            CHECK(gap < 0.06f, "Chiang: amostragem = avaliação (diferença %.3f)", gap);
        }
    }
    // Absorption darkens it
    HairBsdfTest t;
    memset(&t, 0, sizeof t);
    t.model = 0;
    t.color[0] = 0.2f, t.color[1] = 0.1f, t.color[2] = 0.05f;
    t.roughness = t.radial = 0.3f, t.ior = 1.55f, t.offset = 0.0349066f, t.aspect = 1.0f;
    float e[3], s[3];
    hair_bsdf_albedo(&t, v3(0, 0, 1), 60000, e, s, NULL);
    CHECK(e[0] < 0.95f && e[2] < e[1] && e[1] < e[0], "Chiang castanho: mais escuro e mais vermelho (%.3f %.3f %.3f)", e[0], e[1], e[2]);
}

// --- Scenes ---

// A plane surface out of the render and straight strands along Y over it, `n` per side, radius r: guides only.
static int hs_strands(Scene* s, int n, float r, int* surface) {
    int pl = scene_add_primitive(s, PRIM_PLANE, v3(0, 0, 0));
    s->objects[pl].hide_render = true;
    int ho = scene_add_hair(s, pl, HAIR_PRESET_EMPTY);
    Hair* h = object_hair(s, &s->objects[ho]);
    const Mesh* m = &s->meshes[s->objects[pl].mesh];
    for (int i = 0; i < n; i++) {
        float x = -0.9f + 1.8f * ((float)i + 0.5f) / (float)n;
        vec3 pts[5];
        for (int k = 0; k < 5; k++) pts[k] = v3(x, -0.9f + 1.8f * (float)k / 4.0f, 0.02f);
        uint32_t tri;
        float bary[2], uv[2];
        hair_closest_on_mesh(m, pts[0], &tri, bary);
        hair_surface_point(m, tri, bary, NULL, uv);
        guides_add(&h->guides, pts, 5, tri, bary, uv);
    }
    h->children = false;
    h->radius_root = h->radius_tip = r;
    h->segments_render = 4;
    hair_changed(h);
    if (surface) *surface = pl;
    return ho;
}

static int hs_material(Scene* s, int obj, int shader) {
    int m = mat_new(s, "Hair");
    NodeTree* t = s->materials[m].tree;
    int n = nadd(t, shader), o = nadd(t, NODE_OUTPUT_MATERIAL);
    nlink(t, n, 0, o, 0);
    object_set_material(&s->objects[obj], m);
    return m;
}

// Strands of every hair shader under a sun: finite images, the CPU and the GPU alike
static void test_hairshade_render(void) {
    printf("hairshade: render dos shaders de hair (CPU × GPU)\n");
    static const int shaders[] = { NODE_BSDF_HAIR_PRINCIPLED, NODE_BSDF_HAIR_PRINCIPLED, NODE_BSDF_HAIR, NODE_BSDF_HAIR,
                                   NODE_BSDF_HAIR_TOON };
    static const char* const names[] = { "Principled Hair (Chiang)", "Principled Hair (Huang)", "Hair (reflexão)",
                                         "Hair (transmissão)", "Hair Toon" };
    for (int i = 0; i < 5; i++) {
        static Scene s;
        empty_scene(&s);
        s.render.world_color[0] = s.render.world_color[1] = s.render.world_color[2] = 0.05f;
        int ho = hs_strands(&s, 24, 0.012f, NULL);
        int m = hs_material(&s, ho, shaders[i]);
        NodeTree* t = s.materials[m].tree;
        if (i == 1) t->nodes[0].prop[0] = HAIR_MODEL_HUANG;
        if (i == 3) t->nodes[0].prop[0] = 1;
        if (i < 2) nset(t, 0, 0, 0.6f, 0.35f, 0.2f);
        int sun = scene_add_light(&s, v3(0, 0, 3));
        s.objects[sun].light_type = LIGHT_SUN;
        s.objects[sun].light_power_w = 4.0f;
        s.objects[sun].rot = v3(i == 3 ? 2.6f : 0.6f, 0.0f, 0.7f);
        scene_evaluate(&s, -1);
        RenderCamera cam = cam_down(v3(0, 0, 3), 1.0f, 48, 48);
        float* a = cpu_image(&s, &cam, 64);
        float* b = gpu_image(&s, &cam, 64, NULL);
        bool finite = a != NULL;
        for (int k = 0; a && k < 48 * 48 * 3; k++) finite = finite && isfinite(a[k]) && a[k] >= 0.0f;
        float ma = a ? image_mean(a, 48, 48) : -1.0f, mb = b ? image_mean(b, 48, 48) : ma;
        CHECK(finite && ma > 0.05f * 0.5f, "%s: imagem finita e o hair visível (média %.4f)", names[i], ma);
        if (b) CHECK(fabsf(ma - mb) <= 0.04f * ma + 2e-3f, "%s: CPU %.4f × GPU %.4f", names[i], ma, mb);
        free(a), free(b);
        scene_clear(&s);
    }
}

// Hair Info: the intercept from root (dark) to tip (bright) through an Emission; Random differs between strands
static void test_hairshade_info(void) {
    printf("hairshade: Informações do hair\n");
    static Scene s;
    empty_scene(&s);
    int ho = hs_strands(&s, 12, 0.03f, NULL);
    int m = hs_material(&s, ho, NODE_EMISSION);
    NodeTree* t = s.materials[m].tree;
    int info = nadd(t, NODE_HAIR_INFO);
    nlink(t, info, 1, 0, 0); // Intercept -> Emission color
    scene_evaluate(&s, -1);
    RenderCamera cam = cam_down(v3(0, 0, 3), 1.0f, 40, 40);
    float* a = cpu_image(&s, &cam, 16);
    if (a) {
        float root[3], tip[3];
        region_mean(a, 40, 0, 34, 40, 38, root); // rows from the top: +Y (the tips) first
        region_mean(a, 40, 0, 2, 40, 6, tip);
        CHECK(tip[0] > root[0] * 3.0f && tip[0] > 0.1f, "interceptação: raiz %.3f, ponta %.3f", root[0], tip[0]);
    }
    free(a);
    // Random -> color: the strands differ
    nodetree_unlink_input(t, 0, 0);
    nlink(t, info, 5, 0, 0);
    a = cpu_image(&s, &cam, 16);
    if (a) {
        float lo = 1e9f, hi = -1e9f;
        for (int x = 2; x < 38; x++) {
            float v = a[(20 * 40 + x) * 3];
            if (v > 0.01f) lo = fminf(lo, v), hi = fmaxf(hi, v);
        }
        CHECK(hi - lo > 0.2f, "aleatório varia entre os fios (%.3f..%.3f)", lo, hi);
    }
    free(a);
    // Length: 1.8 m strands
    nodetree_unlink_input(t, 0, 0);
    int mth = nadd(t, NODE_MATH);
    t->nodes[mth].prop[0] = MATH_MULTIPLY;
    t->nodes[mth].in[1][0] = 0.1f;
    nlink(t, info, 2, mth, 0);
    nlink(t, mth, 0, 0, 0);
    a = cpu_image(&s, &cam, 16);
    if (a) {
        float mx = 0.0f;
        for (int k = 0; k < 40 * 40; k++) mx = fmaxf(mx, a[k * 3]);
        CHECK(fabsf(mx - 0.18f) < 0.01f, "comprimento: 1,8 m (%.3f / 0,1)", mx);
    }
    free(a);
    scene_clear(&s);
}

// The plane as two quads: x -1..0 (u 0..0.5) and 0..1 (u 0.5..1)
static void hs_two_faces(Mesh* m) {
    mesh_free(m);
    mesh_reset(m);
    for (int y = 0; y < 2; y++)
        for (int x = 0; x < 3; x++) mesh_add_vert(m, v3(-1.0f + (float)x, y ? 1.0f : -1.0f, 0.0f));
    uint32_t f0[4] = { 0, 1, 4, 3 }, f1[4] = { 1, 2, 5, 4 };
    float uv0[4][2] = { { 0, 0 }, { 0.5f, 0 }, { 0.5f, 1 }, { 0, 1 } }, uv1[4][2] = { { 0.5f, 0 }, { 1, 0 }, { 1, 1 }, { 0.5f, 1 } };
    mesh_add_face_uv(m, f0, (const float (*)[2])uv0, 4);
    mesh_add_face_uv(m, f1, (const float (*)[2])uv1, 4);
    mesh_rebuild(m);
}

// Material modes: the surface face's material, and the surface color at the root from an image texture
static void test_hairshade_modes(void) {
    printf("hairshade: modos de material do hair\n");
    static Scene s;
    empty_scene(&s);
    int pl;
    int ho = hs_strands(&s, 20, 0.02f, &pl);
    Hair* h = object_hair(&s, &s.objects[ho]);
    // The surface: left faces red, right faces blue (two slots, emission) on a subdivided plane
    Mesh* sm = &s.meshes[s.objects[pl].mesh];
    int red = hs_material(&s, pl, NODE_EMISSION);
    nset(s.materials[red].tree, 0, 0, 1, 0, 0);
    int blue = scene_add_material(&s, "Azul");
    nodetree_init(s.materials[blue].tree);
    NodeTree* bt = s.materials[blue].tree;
    int be = nadd(bt, NODE_EMISSION), bo = nadd(bt, NODE_OUTPUT_MATERIAL);
    nlink(bt, be, 0, bo, 0);
    nset(bt, be, 0, 0, 0, 1);
    Object* so = &s.objects[pl];
    so->slot_count = 2;
    so->mat_slots[0] = red, so->mat_slots[1] = blue;
    hs_two_faces(sm); // left and right halves, UVs u 0..0.5 and 0.5..1
    sm->face_mat[0] = 0, sm->face_mat[1] = 1;
    h->mat_mode = HAIR_MAT_SURFACE;
    hair_reattach(h, sm);
    hair_changed(h);
    scene_evaluate(&s, -1);
    RenderCamera cam = cam_down(v3(0, 0, 3), 1.0f, 40, 40);
    float* a = cpu_image(&s, &cam, 8);
    if (a) {
        float l[3], r[3];
        region_mean(a, 40, 2, 10, 18, 30, l);
        region_mean(a, 40, 22, 10, 38, 30, r);
        CHECK(l[0] > 0.2f && l[2] < 0.02f && r[2] > 0.2f && r[0] < 0.02f,
              "material da superfície: fios à esquerda vermelhos (%.2f %.2f), à direita azuis (%.2f %.2f)", l[0], l[2], r[0], r[2]);
    }
    free(a);
    // Surface color: the surface's material is an image (red left, green right) and the hair's an Emission
    int img_m = scene_add_material(&s, "Imagem");
    NodeTree* it = s.materials[img_m].tree;
    int ip = nodetree_surface_principled(it);
    int tex = nadd(it, NODE_TEX_IMAGE);
    const char* path = "hairshade_surface.png";
    {
        uint8_t px[8 * 8 * 4];
        for (int y = 0; y < 8; y++)
            for (int x = 0; x < 8; x++) {
                uint8_t* p = px + (y * 8 + x) * 4;
                p[0] = x < 4 ? 255 : 0, p[1] = x < 4 ? 0 : 255, p[2] = 0, p[3] = 255;
            }
        png_write_rgba(path, px, 8, 8);
    }
    snprintf(it->nodes[tex].image, sizeof it->nodes[tex].image, "%s", path);
    nlink(it, tex, 0, ip, 0);
    so->slot_count = 1;
    so->mat_slots[0] = img_m;
    int hm = hs_material(&s, ho, NODE_EMISSION);
    (void)hm;
    h->mat_mode = HAIR_MAT_SURFACE_COLOR;
    hair_changed(h);
    scene_evaluate(&s, -1);
    a = cpu_image(&s, &cam, 8);
    float* b = gpu_image(&s, &cam, 8, NULL);
    if (a) {
        float l[3], r[3];
        region_mean(a, 40, 2, 10, 18, 30, l);
        region_mean(a, 40, 22, 10, 38, 30, r);
        CHECK(l[0] > 0.2f && l[1] < 0.02f && r[1] > 0.2f && r[0] < 0.02f,
              "cor da superfície (textura): esquerda vermelha (%.2f %.2f), direita verde (%.2f %.2f)", l[0], l[1], r[0], r[1]);
        if (b) CHECK(fabsf(image_mean(a, 40, 40) - image_mean(b, 40, 40)) < 0.01f, "cor da superfície: CPU = GPU");
    }
    free(a), free(b);
    // The viewport's colors follow the same
    const HairShade* vs = hair_shade_viewport(&s, h, -1);
    bool ok = vs && vs->count == h->guides.count;
    for (uint32_t i = 0; ok && i < vs->count; i++) {
        float x = h->guides.pts[h->guides.start[i]].x;
        ok = x < -0.1f ? vs->color[i * 3] > 0.9f : (x > 0.1f ? vs->color[i * 3 + 1] > 0.9f : true);
    }
    CHECK(ok, "viewport: a cor de cada fio é a da superfície");
    // Mode own, the textured views (Material Preview, Solid > Texture): the hair's own material, a Principled Hair whose
    // Color is the image by the surface's UV (the fur of the .blend files), per strand; without a textured view, none
    int fur = scene_add_material(&s, "Pelo");
    nodetree_init(s.materials[fur].tree);
    NodeTree* ft = s.materials[fur].tree;
    int fh = nadd(ft, NODE_BSDF_HAIR_PRINCIPLED), fo = nadd(ft, NODE_OUTPUT_MATERIAL), fi = nadd(ft, NODE_TEX_IMAGE);
    ft->nodes[fh].prop[1] = HAIR_PARAM_COLOR;
    snprintf(ft->nodes[fi].image, sizeof ft->nodes[fi].image, "%s", path);
    nlink(ft, fi, 0, fh, 0);
    nlink(ft, fh, 0, fo, 0);
    h->mat_mode = HAIR_MAT_OWN;
    hair_changed(h);
    CHECK(hair_shade_viewport(&s, h, -1) == NULL, "viewport, modo próprio sem vista com textura: uma cor só");
    vs = hair_shade_viewport(&s, h, fur);
    ok = vs && vs->count == h->guides.count;
    for (uint32_t i = 0; ok && i < vs->count; i++) {
        float x = h->guides.pts[h->guides.start[i]].x;
        const float* c = vs->color + i * 3;
        ok = x < -0.1f ? c[0] > 0.9f && c[1] < 0.1f : (x > 0.1f ? c[1] > 0.9f && c[0] < 0.1f : true);
    }
    CHECK(ok, "viewport, modo próprio: a textura do material do fio pelo UV da raiz (esquerda vermelha, direita verde)");
    // Melanin: no color input, the fiber's albedo (material_viewport_color) on every strand
    ft->nodes[fh].prop[1] = HAIR_PARAM_MELANIN;
    vs = hair_shade_viewport(&s, h, fur);
    float alb[3];
    material_viewport_color(&s.materials[fur], alb);
    ok = vs && vs->count > 0;
    for (uint32_t i = 0; ok && i < vs->count; i++) ok = fabsf(vs->color[i * 3] - alb[0]) < 1e-5f && fabsf(vs->color[i * 3 + 2] - alb[2]) < 1e-5f;
    CHECK(ok, "viewport, modo próprio por melanina: o albedo da fibra (%.3f %.3f %.3f)", alb[0], alb[1], alb[2]);
    tl_remove_file(path);
    scene_clear(&s);
}

// Against Cycles 5.1 (tests/data/hair/cycles_hair.json, tools/cycles_hair.py): the same sheet of 24 strands under a sun
// from above or behind, each hair shader; the images' mean color. The cases in the script's order.
typedef struct HsCycles {
    int node, model, param, comp;
    float color[3], melanin, redness, coat, roughness, aspect, r, tt, trt;
    bool back;
} HsCycles;

static void test_hairshade_cycles(void) {
    printf("hairshade: contra o Cycles 5.1 (Principled Hair Chiang e Huang, Hair BSDF)\n");
    static const HsCycles cases[] = {
        { NODE_BSDF_HAIR_PRINCIPLED, 0, HAIR_PARAM_COLOR, 0, { 0.6f, 0.35f, 0.2f }, 0.8f, 1.0f, 0.0f, 0.3f, 0.85f, 1, 1, 1, false },
        { NODE_BSDF_HAIR_PRINCIPLED, 0, HAIR_PARAM_COLOR, 0, { 0.6f, 0.35f, 0.2f }, 0.8f, 1.0f, 0.0f, 0.3f, 0.85f, 1, 1, 1, true },
        { NODE_BSDF_HAIR_PRINCIPLED, 0, HAIR_PARAM_MELANIN, 0, { 0.6f, 0.35f, 0.2f }, 0.5f, 0.6f, 0.0f, 0.3f, 0.85f, 1, 1, 1, false },
        { NODE_BSDF_HAIR_PRINCIPLED, 0, HAIR_PARAM_ABSORPTION, 0, { 0.6f, 0.35f, 0.2f }, 0.8f, 1.0f, 0.5f, 0.2f, 0.85f, 1, 1, 1, false },
        { NODE_BSDF_HAIR_PRINCIPLED, 1, HAIR_PARAM_COLOR, 0, { 0.6f, 0.35f, 0.2f }, 0.8f, 1.0f, 0.0f, 0.3f, 1.0f, 1, 1, 1, false },
        { NODE_BSDF_HAIR_PRINCIPLED, 1, HAIR_PARAM_COLOR, 0, { 0.6f, 0.35f, 0.2f }, 0.8f, 1.0f, 0.0f, 0.3f, 1.0f, 1, 1, 1, true },
        { NODE_BSDF_HAIR_PRINCIPLED, 1, HAIR_PARAM_COLOR, 0, { 0.6f, 0.35f, 0.2f }, 0.8f, 1.0f, 0.0f, 0.3f, 1.0f, 1, 0, 0, false },
        { NODE_BSDF_HAIR_PRINCIPLED, 1, HAIR_PARAM_COLOR, 0, { 0.6f, 0.35f, 0.2f }, 0.8f, 1.0f, 0.0f, 0.3f, 1.0f, 0, 1, 0, true },
        { NODE_BSDF_HAIR_PRINCIPLED, 1, HAIR_PARAM_COLOR, 0, { 0.6f, 0.35f, 0.2f }, 0.8f, 1.0f, 0.0f, 0.3f, 1.0f, 0, 0, 1, false },
        { NODE_BSDF_HAIR_PRINCIPLED, 1, HAIR_PARAM_MELANIN, 0, { 0.6f, 0.35f, 0.2f }, 0.4f, 1.0f, 0.0f, 0.3f, 0.6f, 1, 1, 1, false },
        { NODE_BSDF_HAIR, 0, 0, 0, { 0.8f, 0.6f, 0.4f }, 0, 0, 0, 0, 0, 0, 0, 0, false },
        { NODE_BSDF_HAIR, 0, 0, 1, { 0.8f, 0.6f, 0.4f }, 0, 0, 0, 0, 0, 0, 0, 0, true },
    };
    int nc = (int)(sizeof cases / sizeof cases[0]);
    char path[600];
    snprintf(path, sizeof path, "%s/tests/data/hair/cycles_hair.json", TLENDER_SOURCE_DIR);
    JV* j = j_load(path);
    JV* list = jget(j, "cases");
    CHECK(j && jlen(list) == nc, "referência do Cycles %s (%d casos)", path, jlen(list));
    if (!j || jlen(list) != nc) {
        j_free(j);
        return;
    }
    int res = (int)jnum(jget(j, "w"), 48);
    for (int i = 0; i < nc; i++) {
        if (getenv("HS_ONLY") && atoi(getenv("HS_ONLY")) != i) continue;
        const HsCycles* cs = &cases[i];
        JV* c = jat(list, i);
        static Scene s;
        empty_scene(&s);
        s.render.world_color[0] = s.render.world_color[1] = s.render.world_color[2] = 0.05f;
        int ho = hs_strands(&s, 24, 0.012f, NULL);
        int m = hs_material(&s, ho, cs->node);
        Node* n = &s.materials[m].tree->nodes[0];
        for (int k = 0; k < 3; k++) n->in[0][k] = cs->color[k];
        if (cs->node == NODE_BSDF_HAIR) {
            n->prop[0] = cs->comp;
        } else {
            n->prop[0] = cs->model;
            n->prop[1] = cs->param;
            n->in[1][0] = cs->melanin, n->in[2][0] = cs->redness, n->in[8][0] = cs->coat, n->in[6][0] = cs->roughness;
            n->in[5][0] = cs->aspect, n->in[14][0] = cs->r, n->in[15][0] = cs->tt, n->in[16][0] = cs->trt;
        }
        int sun = scene_add_light(&s, v3(0, 0, 3));
        s.objects[sun].light_type = LIGHT_SUN;
        s.objects[sun].light_power_w = 4.0f;
        s.objects[sun].light_angle = 0.0f;
        s.objects[sun].rot = v3(cs->back ? 2.6f : 0.6f, 0.0f, 0.7f);
        scene_evaluate(&s, -1);
        RenderCamera cam = cam_down(v3(0, 0, 3), 1.0f, res, res);
        float* a = cpu_image(&s, &cam, 512);
        float* b = gpu_image(&s, &cam, 512, NULL);
        float ref[3], ma[3] = { 0, 0, 0 }, mb[3] = { 0, 0, 0 };
        for (int k = 0; k < 3; k++) ref[k] = (float)jnum(jat(jget(c, "mean"), k), 0.0);
        if (a) region_mean(a, res, 0, 0, res, res, ma);
        if (b) region_mean(b, res, 0, 0, res, res, mb);
        float da = 0.0f, db = 0.0f;
        for (int k = 0; k < 3; k++) {
            da = fmaxf(da, fabsf(ma[k] - ref[k]) / ref[k]);
            db = fmaxf(db, fabsf(mb[k] - ref[k]) / ref[k]);
        }
        const char* name = jstr(jget(c, "name"));
        printf("  %-18s Cycles %.4f %.4f %.4f  CPU %.4f %.4f %.4f  GPU %.4f %.4f %.4f\n", name, ref[0], ref[1], ref[2], ma[0],
               ma[1], ma[2], mb[0], mb[1], mb[2]);
        float tol = 0.05f;
        CHECK(a && da <= tol, "%s: CPU dentro de %.0f%% do Cycles (%.1f%%)", name, tol * 100.0f, da * 100.0f);
        if (b) CHECK(db <= tol, "%s: GPU dentro de %.0f%% do Cycles (%.1f%%)", name, tol * 100.0f, db * 100.0f);
        free(a), free(b);
        scene_clear(&s);
    }
    j_free(j);
}

// Particle Info on a Halo sphere: one particle born at frame 1 with a life of 50 frames, seen at frame 21 through an
// Emission of Age / Lifetime (0.4) and of Size
static void test_hairshade_particle_info(void) {
    printf("hairshade: Informações da partícula (esferas)\n");
    static Scene s;
    empty_scene(&s);
    s.render.max_bounces = 0;
    int em = scene_add_primitive(&s, PRIM_PLANE, v3(0, 0, 0));
    s.objects[em].hide_render = true;
    int m = hs_material(&s, em, NODE_EMISSION);
    NodeTree* t = s.materials[m].tree;
    int info = nadd(t, NODE_PARTICLE_INFO), div = nadd(t, NODE_MATH);
    t->nodes[div].prop[0] = MATH_DIVIDE;
    nlink(t, info, 2, div, 0);
    nlink(t, info, 3, div, 1);
    nlink(t, div, 0, 0, 0);
    int sys = particles_add_system(&s, em);
    ParticleSettings* ps = &s.particles.settings[s.particles.systems[sys].settings];
    ps->count = 1;
    ps->frame_start = ps->frame_end = 1.0f;
    ps->lifetime = 50.0f;
    ps->physics_type = PART_PHYS_NONE;
    ps->particle_size = 0.4f;
    particles_touch(&s, sys);
    s.frame_current = 21;
    anim_evaluate_scene(&s, 21.0f);
    scene_evaluate(&s, -1);
    RenderCamera cam = cam_down(v3(0, 0, 5), 1.2f, 40, 40);
    for (int pass = 0; pass < 2; pass++) {
        if (pass == 1) { // Size
            nodetree_unlink_input(t, 0, 0);
            nlink(t, info, 5, 0, 0);
        }
        float* a = cpu_image(&s, &cam, 8);
        float* b = gpu_image(&s, &cam, 8, NULL);
        float ma = 0.0f, mb = 0.0f;
        for (int k = 0; a && k < 40 * 40; k++) ma = fmaxf(ma, a[k * 3]);
        for (int k = 0; b && k < 40 * 40; k++) mb = fmaxf(mb, b[k * 3]);
        CHECK(a && fabsf(ma - 0.4f) < 0.01f, "%s: 0,4 (%.3f)", pass ? "tamanho" : "idade / tempo de vida", ma);
        if (b) CHECK(fabsf(mb - ma) < 0.01f, "%s: CPU = GPU (%.3f)", pass ? "tamanho" : "idade", mb);
        free(a), free(b);
    }
    scene_clear(&s);
}

// Every preset compiles and renders (finite, visible), on the CPU and the GPU; Rain and Sparks get theirs
static void test_hairshade_presets(void) {
    printf("hairshade: predefinições de material\n");
    for (int p = 0; p < MATPRESET_COUNT; p++) {
        NodeTree* t = malloc(sizeof *t);
        material_preset_build(t, p);
        SvmCompiled c;
        svm_compile_material(t, &c, true);
        CHECK(c.ok && c.surface_entry >= 0, "%s: compila (%s)", material_preset_name(p), c.ok ? "ok" : c.error);
        svm_compiled_free(&c);
        free(t);
        static Scene s;
        empty_scene(&s);
        s.render.world_color[0] = s.render.world_color[1] = s.render.world_color[2] = 0.3f;
        int target;
        if (material_preset_is_hair(p)) {
            target = hs_strands(&s, 16, 0.02f, NULL);
        } else {
            target = scene_add_primitive(&s, PRIM_UV_SPHERE, v3(0, 0, 0));
        }
        int m = scene_add_material_preset(&s, p);
        object_set_material(&s.objects[target], m);
        int sun = scene_add_light(&s, v3(0, 0, 3));
        s.objects[sun].light_type = LIGHT_SUN;
        s.objects[sun].light_power_w = 3.0f;
        s.objects[sun].rot = v3(0.5f, 0.2f, 0.0f);
        scene_evaluate(&s, -1);
        RenderCamera cam = cam_down(v3(0, 0, 3), 1.1f, 32, 32);
        float* a = cpu_image(&s, &cam, 32);
        float* b = gpu_image(&s, &cam, 32, NULL);
        bool finite = a != NULL;
        for (int k = 0; a && k < 32 * 32 * 3; k++) finite = finite && isfinite(a[k]) && a[k] >= 0.0f;
        float ma = a ? image_mean(a, 32, 32) : 0.0f, mb = b ? image_mean(b, 32, 32) : ma;
        CHECK(finite && ma > 0.02f, "%s: renderiza (média %.3f)", material_preset_name(p), ma);
        if (b) CHECK(fabsf(ma - mb) <= 0.06f * ma + 0.004f, "%s: CPU %.4f × GPU %.4f", material_preset_name(p), ma, mb);
        free(a), free(b);
        scene_clear(&s);
    }
    // The particle presets Rain and Sparks
    static Scene s;
    empty_scene(&s);
    int em = scene_add_primitive(&s, PRIM_PLANE, v3(0, 0, 0));
    int sys = particles_add_system(&s, em);
    particles_apply_preset(&s, sys, PART_PRESET_RAIN);
    ParticleSettings* ps = &s.particles.settings[s.particles.systems[sys].settings];
    int mi = object_material(&s.objects[em], ps->material_slot - 1);
    CHECK(mi >= 0 && strcmp(s.materials[mi].name, TR(material_preset_name(MATPRESET_RAINDROP))) == 0,
          "Chuva: as gotas usam o material Gota de chuva (slot %d)", ps->material_slot);
    int sys2 = particles_add_system(&s, em);
    particles_apply_preset(&s, sys2, PART_PRESET_SPARKS);
    ps = &s.particles.settings[s.particles.systems[sys2].settings];
    mi = object_material(&s.objects[em], ps->material_slot - 1);
    CHECK(mi >= 0 && strcmp(s.materials[mi].name, TR(material_preset_name(MATPRESET_SPARK))) == 0,
          "Faíscas: o material Faísca (slot %d)", ps->material_slot);
    particles_apply_preset(&s, sys, PART_PRESET_RAIN); // again: the same material, no new slot
    CHECK(s.objects[em].slot_count == 3 && s.material_count == 2, "reaplicar reaproveita o material (%d slots, %d materiais)",
          s.objects[em].slot_count, s.material_count);
    scene_clear(&s);
}

// The hair nodes from files Blender saved (tools/hair_nodes_blend.py, 4.0 and 5.1): types, props and links.
static int hs_find_node(const NodeTree* t, int type) {
    for (int i = 0; t && i < t->node_count; i++)
        if (t->nodes[i].type == type) return i;
    return -1;
}

static int hs_input(const NodeDef* d, const char* name) {
    for (int i = 0; i < d->nin; i++)
        if (strcmp(d->in[i].name, name) == 0) return i;
    return -1;
}

static void test_hairshade_blend(void) {
    printf("hairshade: nodes de hair do .blend (4.0, 5.1)\n");
    static const char* const tags[] = { "v400", "v501" };
    for (int v = 0; v < 2; v++) {
        char path[512], err[256] = "";
        snprintf(path, sizeof path, "%s/tests/data/hair/hair_nodes_%s.blend", TLENDER_SOURCE_DIR, tags[v]);
        Scene s;
        scene_init_empty(&s);
        BlendImport imp;
        BlendImportOptions opt;
        blend_import_options_default(&opt);
        bool ok = blend_import_file(&s, path, &opt, &imp, err, sizeof err);
        CHECK(ok, "%s: importar: %s", tags[v], err);
        if (!ok) {
            scene_clear(&s);
            continue;
        }
        CHECK(imp.ignored_nodes == 0 && imp.ignored_links == 0, "%s: nada ignorado (%d nodes, %d ligações)", tags[v],
              imp.ignored_nodes, imp.ignored_links);
        const NodeTree *a = NULL, *b = NULL;
        for (int m = 0; m < s.material_count; m++) {
            if (strcmp(s.materials[m].name, "HairHuang") == 0) a = s.materials[m].tree;
            if (strcmp(s.materials[m].name, "HairT") == 0) b = s.materials[m].tree;
        }
        int h = hs_find_node(a, NODE_BSDF_HAIR_PRINCIPLED), info = hs_find_node(a, NODE_HAIR_INFO);
        CHECK(h >= 0 && a->nodes[h].prop[0] == HAIR_MODEL_HUANG && a->nodes[h].prop[1] == HAIR_PARAM_MELANIN &&
                  fabsf(a->nodes[h].in[1][0] - 0.3f) < 1e-5f && info >= 0 && nodetree_input_link(a, h, hs_input(node_def(NODE_BSDF_HAIR_PRINCIPLED), "Random Color")) >= 0,
              "%s: Principled Hair (Huang, melanina 0,3) com o Hair Info ligado", tags[v]);
        int hb = hs_find_node(b, NODE_BSDF_HAIR), pi = hs_find_node(b, NODE_PARTICLE_INFO);
        CHECK(hb >= 0 && b->nodes[hb].prop[0] == 1 && pi >= 0 && b->link_count == 4,
              "%s: Hair BSDF (Transmissão) e Particle Info ligados (%d ligações)", tags[v], b ? b->link_count : -1);
        blend_import_free(&imp);
        scene_clear(&s);
    }
}

static void test_hairshade_all(void) {
    test_hairshade_nodes();
    test_hairshade_energy();
    test_hairshade_blend();
}

static void test_hairshade_gpu(void) {
    test_hairshade_render();
    test_hairshade_particle_info();
    test_hairshade_presets();
    test_hairshade_cycles();
    test_hairshade_info();
    test_hairshade_modes();
}

// tlender_tests hairshade-view <file.blend|.tlend>: each hair's colors in the textured views (Material Preview, Solid >
// Texture): its material mode, the material, and the strands' colors (the range and the mean), as hair_draw.c gets them.
static int hairshade_view_file(const char* path) {
    static Scene s;
    scene_init_empty(&s);
    char err[256] = "";
    bool ok;
    size_t n = strlen(path);
    if (n > 6 && strcmp(path + n - 6, ".blend") == 0) {
        BlendImport imp;
        ok = bi_import(&s, path, false, &imp);
        if (ok) blend_import_free(&imp);
    } else ok = scene_load_file(&s, NULL, path, err, sizeof err);
    if (!ok) {
        printf("não abriu %s %s\n", path, err);
        return 1;
    }
    scene_evaluate(&s, -1);
    int hairs = 0;
    for (int i = 0; i < s.object_count; i++) {
        Object* o = &s.objects[i];
        Hair* h = object_hair(&s, o);
        if (!h) continue;
        hairs++;
        int own = o->slot_count > 0 ? object_material(o, 0) : -1;
        float flat[3] = { h->color[0], h->color[1], h->color[2] };
        if (own >= 0) material_viewport_color(&s.materials[own], flat);
        const HairShade* sh = h->kind == HAIR_STRANDS ? hair_shade_viewport(&s, h, own) : NULL;
        float lo[3] = { 1e9f, 1e9f, 1e9f }, hi[3] = { -1e9f, -1e9f, -1e9f }, mean[3] = { 0, 0, 0 };
        for (uint32_t k = 0; sh && sh->color && k < sh->count; k++)
            for (int c = 0; c < 3; c++) {
                float v = sh->color[k * 3 + c];
                lo[c] = fminf(lo[c], v), hi[c] = fmaxf(hi[c], v), mean[c] += v / (float)sh->count;
            }
        printf("%s: modo %d, material %s, cor única antes %.3f %.3f %.3f; por fio %u fios", o->name, h->mat_mode,
               own >= 0 ? s.materials[own].name : "(nenhum)", flat[0], flat[1], flat[2], sh ? sh->count : 0);
        if (sh && sh->count)
            printf(", média %.3f %.3f %.3f, faixa R %.3f..%.3f G %.3f..%.3f B %.3f..%.3f", mean[0], mean[1], mean[2], lo[0], hi[0],
                   lo[1], hi[1], lo[2], hi[2]);
        printf("\n");
    }
    printf("%d hair(s)\n", hairs);
    scene_clear(&s);
    return 0;
}

static int test_hairshade_main(void) {
    test_hairshade_all();
    char err[256] = "";
    g_gpu_ok = test_gpu_device(err, sizeof err);
    if (!g_gpu_ok) printf("  (sem GPU: %s)\n", err);
    test_hairshade_gpu();
    if (g_gpu_ok) {
        gpu_device_destroy(&g_gpu);
        g_gpu_ok = false;
    }
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
