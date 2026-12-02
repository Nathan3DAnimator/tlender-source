// Mesh maps (meshmaps.c): analytic shapes (plane, a relief, a corner, sphere, plate), high x low, the normal map read
// back by the Normal Map node in the renderer, dilation, UDIM, material slot, ID, by name, cancel; bench-bake.
// Included by test_core.c (after test_shading.c: mat_new, nadd, nlink, cam_down, cpu_image).
#include "meshmaps.h"
#include "meshmaps_gpu.h"
#include "tasks.h"

// A grid object: n x n quads over [x0, x0 + size]^2 at height h(x, y), UV = the unit square (or uv_rect).
typedef float (*MmHeight)(float x, float y);

static int mm_grid(Scene* s, const char* name, int n, float x0, float size, MmHeight h, const float uv_rect[4]) {
    int mi = scene_alloc_mesh(s);
    if (mi < 0) return -1;
    Mesh* m = &s->meshes[mi];
    m->refcount = 1;
    for (int j = 0; j <= n; j++)
        for (int i = 0; i <= n; i++) {
            float x = x0 + size * (float)i / n, y = x0 + size * (float)j / n;
            mesh_add_vert(m, v3(x, y, h ? h(x, y) : 0.0f));
        }
    float u0 = uv_rect ? uv_rect[0] : 0.0f, v0 = uv_rect ? uv_rect[1] : 0.0f;
    float us = uv_rect ? uv_rect[2] - uv_rect[0] : 1.0f, vs = uv_rect ? uv_rect[3] - uv_rect[1] : 1.0f;
    for (int j = 0; j < n; j++)
        for (int i = 0; i < n; i++) {
            uint32_t a = (uint32_t)(j * (n + 1) + i);
            uint32_t q[4] = { a, a + 1, a + (uint32_t)n + 2, a + (uint32_t)n + 1 };
            float uv[4][2] = { { u0 + us * i / n, v0 + vs * j / n }, { u0 + us * (i + 1) / n, v0 + vs * j / n },
                               { u0 + us * (i + 1) / n, v0 + vs * (j + 1) / n }, { u0 + us * i / n, v0 + vs * (j + 1) / n } };
            mesh_add_face_uv(m, q, (const float(*)[2])uv, 4);
        }
    mesh_rebuild(m);
    Object* o = scene_new_object(s, OBJ_MESH, name, v3(0, 0, 0));
    o->mesh = mi;
    scene_update_world(s);
    return (int)(o - s->objects);
}

static const float* mm_px(const TexImage* im, int x, int y) { return im->data + ((size_t)y * im->width + x) * im->channels; }

#define MM_A 0.01f
#define MM_K 6.2831853f
static float mm_relief(float x, float y) { return MM_A * sinf(MM_K * x) * cosf(MM_K * y); }
static vec3 mm_relief_normal(float x, float y) {
    float dx = MM_A * MM_K * cosf(MM_K * x) * cosf(MM_K * y), dy = -MM_A * MM_K * sinf(MM_K * x) * sinf(MM_K * y);
    return v3_norm(v3(-dx, -dy, 1.0f));
}

static void test_mm_plane(void) {
    printf("\n[mapas da malha: plano sozinho]\n");
    static Scene s;
    scene_init_empty(&s);
    int lo = mm_grid(&s, "Plano", 2, -1.0f, 2.0f, NULL, NULL);
    MeshMapSettings set;
    meshmaps_settings_default(&set);
    set.width = set.height = 64;
    set.ao_rays = 16;
    MeshMapSet maps = { 0 };
    char err[256] = "";
    bool ok = meshmaps_bake(&s, lo, &set, &maps, 0, err, sizeof err);
    CHECK(ok, "assou o plano: %s", err);
    if (!ok) return;
    int bad_n = 0, bad_w = 0, bad_h = 0, bad_ao = 0, bad_op = 0, bad_pos = 0, bad_th = 0, bad_c = 0;
    for (int y = 0; y < 64; y++)
        for (int x = 0; x < 64; x++) {
            const float* n = mm_px(&maps.map[MESHMAP_NORMAL], x, y);
            if (fabsf(n[0] - 0.5f) > 1e-4f || fabsf(n[1] - 0.5f) > 1e-4f || fabsf(n[2] - 1.0f) > 1e-4f) bad_n++;
            const float* w = mm_px(&maps.map[MESHMAP_WORLD_NORMAL], x, y);
            if (fabsf(w[2] - 1.0f) > 1e-4f) bad_w++;
            if (fabsf(*mm_px(&maps.map[MESHMAP_HEIGHT], x, y) - 0.5f) > 1e-5f) bad_h++;
            if (*mm_px(&maps.map[MESHMAP_AO], x, y) < 0.999f) bad_ao++;
            if (*mm_px(&maps.map[MESHMAP_OPACITY], x, y) != 1.0f) bad_op++;
            if (*mm_px(&maps.map[MESHMAP_THICKNESS], x, y) < 0.999f) bad_th++;
            if (fabsf(*mm_px(&maps.map[MESHMAP_CURVATURE], x, y) - 0.5f) > 1e-3f) bad_c++;
            const float* p = mm_px(&maps.map[MESHMAP_POSITION], x, y);
            float u = (x + 0.5f) / 64, v = (y + 0.5f) / 64;
            if (fabsf(p[0] - u) > 1e-4f || fabsf(p[1] - v) > 1e-4f) bad_pos++;
        }
    CHECK(bad_n == 0, "normal (0,5; 0,5; 1) em todo pixel (%d diferentes)", bad_n);
    CHECK(bad_w == 0, "normal do mundo +Z (%d)", bad_w);
    CHECK(bad_h == 0, "altura 0,5 sem high poly (%d)", bad_h);
    CHECK(bad_ao == 0, "oclusão 1 num plano aberto (%d)", bad_ao);
    CHECK(bad_op == 0, "opacidade 1 no quadrado UV inteiro (%d)", bad_op);
    CHECK(bad_th == 0, "espessura 1 sem nada atrás (%d)", bad_th);
    CHECK(bad_c == 0, "curvatura 0,5 no plano (%d)", bad_c);
    CHECK(bad_pos == 0, "posição = UV no plano (%d)", bad_pos);
    meshmaps_free(&maps);
    scene_clear(&s);
}

// High = a relief over a flat low poly: the normal and height maps against the analytic surface, and the normal map
// read back by the Normal Map node (a render of Image Texture -> Normal Map -> N * 0.5 + 0.5 as emission).
static void test_mm_relief(void) {
    printf("\n[mapas da malha: high com relevo sobre low plano, ida e volta pelo node Mapa normal]\n");
    static Scene s;
    for (int mirrored = 0; mirrored < 2; mirrored++) {
        empty_scene(&s);
        // low: a 2 x 2 plane on [0, 2]^2 (UVs mirrored in u on the second run: the bitangent's sign)
        float uvr[4] = { mirrored ? 1.0f : 0.0f, 0.0f, mirrored ? 0.0f : 1.0f, 1.0f };
        int lo = mm_grid(&s, "Low", 2, 0.0f, 2.0f, NULL, uvr);
        int hi = mm_grid(&s, "High", 200, -0.1f, 2.2f, mm_relief, NULL);
        MeshMapSettings set;
        meshmaps_settings_default(&set);
        set.width = set.height = 128;
        set.antialiasing = 2;
        set.high_objects[0] = hi;
        set.high_count = 1;
        set.map_mask = (1u << MESHMAP_NORMAL) | (1u << MESHMAP_HEIGHT) | (1u << MESHMAP_WORLD_NORMAL) | (1u << MESHMAP_POSITION);
        MeshMapSet maps = { 0 };
        char err[256] = "";
        bool ok = meshmaps_bake(&s, lo, &set, &maps, 0, err, sizeof err);
        CHECK(ok, "assou o relevo: %s", err);
        if (!ok) continue;
        float worst = 0.0f, worst_h = 0.0f;
        float range = 0.01f * sqrtf(8.0f);
        for (int y = 4; y < 124; y++)
            for (int x = 4; x < 124; x++) {
                float u = (x + 0.5f) / 128, v = (y + 0.5f) / 128;
                float wx = (mirrored ? 1.0f - u : u) * 2.0f, wy = v * 2.0f;
                vec3 ex = mm_relief_normal(wx, wy);
                const float* n = mm_px(&maps.map[MESHMAP_NORMAL], x, y);
                vec3 t = v3_norm(v3(n[0] * 2 - 1, n[1] * 2 - 1, n[2] * 2 - 1));
                if (mirrored) t.x = -t.x; // u mirrored: the tangent points to -X (the bitangent stays +Y)
                worst = fmaxf(worst, acosf(fminf(1.0f, v3_dot(t, ex))) * 57.29578f);
                float eh = 0.5f + 0.5f * mm_relief(wx, wy) / range;
                worst_h = fmaxf(worst_h, fabsf(*mm_px(&maps.map[MESHMAP_HEIGHT], x, y) - eh));
            }
        printf("  %s: pior normal %.3f°, pior altura %.4f\n", mirrored ? "UV espelhada" : "UV normal", worst, worst_h);
        CHECK(worst < 1.0f, "normal tangente = a do high (%s, pior %.3f°)", mirrored ? "UV espelhada" : "UV normal", worst);
        CHECK(worst_h < 0.01f, "altura = relevo / distância (%s, pior %.4f)", mirrored ? "espelhada" : "normal", worst_h);

        // Read back by the renderer: the baked map as an 8-bit PNG, Non-Color, into the Normal Map node
        uint8_t* px = malloc(128 * 128 * 4);
        for (int y = 0; y < 128; y++)
            for (int x = 0; x < 128; x++) {
                const float* n = mm_px(&maps.map[MESHMAP_NORMAL], x, y);
                uint8_t* d = px + ((size_t)(127 - y) * 128 + x) * 4; // PNG rows top first
                for (int c = 0; c < 3; c++) d[c] = (uint8_t)(fminf(fmaxf(n[c], 0.0f), 1.0f) * 255.0f + 0.5f);
                d[3] = 255;
            }
        const char* path = mirrored ? "meshmaps_normal_m.png" : "meshmaps_normal.png";
        png_write_rgba(path, px, 128, 128);
        free(px);
        image_cache_reload(path);
        s.objects[hi].visible = false;
        int m = mat_new(&s, "Normal");
        NodeTree* t = s.materials[m].tree;
        int o = nadd(t, NODE_OUTPUT_MATERIAL), em = nadd(t, NODE_EMISSION), im = nadd(t, NODE_TEX_IMAGE);
        int nm = nadd(t, NODE_NORMAL_MAP), vm = nadd(t, NODE_VECTOR_MATH);
        snprintf(t->nodes[im].image, sizeof t->nodes[im].image, "%s", path);
        t->nodes[im].prop[0] = IMAGE_INTERP_LINEAR;
        t->nodes[im].prop[1] = IMAGE_EXT_EXTEND;
        t->nodes[im].prop[2] = IMAGE_COLORSPACE_NONCOLOR;
        t->nodes[vm].prop[0] = VMATH_MULTIPLY_ADD;
        nset(t, vm, 1, 0.5f, 0.5f, 0.5f);
        nset(t, vm, 2, 0.5f, 0.5f, 0.5f);
        nlink(t, im, 0, nm, 1);
        nlink(t, nm, 0, vm, 0);
        nlink(t, vm, 0, em, 0);
        nlink(t, em, 0, o, 0);
        object_set_material(&s.objects[lo], m);
        scene_update_world(&s);
        imagelib_sync(&s);
        RenderCamera cam = cam_down(v3(1, 1, 5), 1.0f, 64, 64);
        float* img = cpu_image(&s, &cam, 16);
        if (img) {
            float wr = 0.0f;
            for (int y = 4; y < 60; y++)
                for (int x = 4; x < 60; x++) {
                    const float* c = img + ((size_t)(63 - y) * 64 + x) * 3; // render rows top first
                    vec3 n = v3_norm(v3(c[0] * 2 - 1, c[1] * 2 - 1, c[2] * 2 - 1));
                    vec3 ex = mm_relief_normal((x + 0.5f) / 32.0f, (y + 0.5f) / 32.0f);
                    wr = fmaxf(wr, acosf(fminf(1.0f, v3_dot(n, ex))) * 57.29578f);
                }
            printf("  render pelo node Mapa normal (%s): pior %.3f°\n", mirrored ? "UV espelhada" : "UV normal", wr);
            CHECK(wr < 2.0f, "o node Mapa normal devolve a normal do high (%s, pior %.3f°)",
                  mirrored ? "UV espelhada" : "UV normal", wr);
            free(img);
        }
        meshmaps_free(&maps);
        scene_clear(&s);
    }
}

// AO next to a tall wall: on a floor point beside an (almost) infinite wall half of the cosine-weighted hemisphere is
// blocked, AO = 0.5 at any distance.
static void test_mm_ao_corner(void) {
    printf("\n[mapas da malha: oclusão num canto côncavo]\n");
    static Scene s;
    scene_init_empty(&s);
    int mi = scene_alloc_mesh(&s);
    Mesh* m = &s.meshes[mi];
    m->refcount = 1;
    // floor x in [0, 1], y in [-50, 50] (UV left half); wall at x = 0, y in [-50, 50], z in [0, 100] (UV right half)
    uint32_t f0 = mesh_add_vert(m, v3(0, -50, 0)), f1 = mesh_add_vert(m, v3(1, -50, 0));
    uint32_t f2 = mesh_add_vert(m, v3(1, 50, 0)), f3 = mesh_add_vert(m, v3(0, 50, 0));
    uint32_t w0 = mesh_add_vert(m, v3(0, -50, 100)), w1 = mesh_add_vert(m, v3(0, 50, 100));
    uint32_t qf[4] = { f0, f1, f2, f3 };
    float uvf[4][2] = { { 0, 0 }, { 0.45f, 0 }, { 0.45f, 1 }, { 0, 1 } };
    mesh_add_face_uv(m, qf, (const float(*)[2])uvf, 4);
    uint32_t qw[4] = { f0, f3, w1, w0 }; // facing +X
    float uvw[4][2] = { { 0.55f, 0 }, { 1, 0 }, { 1, 1 }, { 0.55f, 1 } };
    mesh_add_face_uv(m, qw, (const float(*)[2])uvw, 4);
    mesh_rebuild(m);
    Object* o = scene_new_object(&s, OBJ_MESH, "Canto", v3(0, 0, 0));
    o->mesh = mi;
    scene_update_world(&s);
    MeshMapSettings set;
    meshmaps_settings_default(&set);
    set.width = set.height = 64;
    set.ao_rays = 256;
    set.ao_distance = 0.0f; // unlimited
    set.map_mask = (1u << MESHMAP_AO) | (1u << MESHMAP_WORLD_NORMAL) | (1u << MESHMAP_BENT_NORMAL);
    MeshMapSet maps = { 0 };
    char err[256] = "";
    bool ok = meshmaps_bake(&s, (int)(o - s.objects), &set, &maps, 0, err, sizeof err);
    CHECK(ok, "assou o canto: %s", err);
    if (!ok) return;
    double sum = 0.0;
    int n = 0;
    float bx = 0.0f;
    for (int y = 16; y < 48; y++)
        for (int x = 4; x < 24; x++) {
            sum += *mm_px(&maps.map[MESHMAP_AO], x, y);
            bx += mm_px(&maps.map[MESHMAP_BENT_NORMAL], x, y)[0] * 2 - 1;
            n++;
        }
    float ao = (float)(sum / n);
    printf("  AO no chão junto da parede: %.4f (esperado 0,5)\n", ao);
    CHECK(fabsf(ao - 0.5f) < 0.02f, "AO = 0,5 junto de uma parede infinita (%.4f)", ao);
    CHECK(bx / n > 0.2f, "normal curvada aponta para longe da parede (+X: %.3f)", bx / n);
    meshmaps_free(&maps);
    scene_clear(&s);
}

// Curvature of a sphere: 0.5 + 0.5 * (1 / R) * scale * diagonal; inverted (normals inward) below 0.5.
static void test_mm_sphere(void) {
    printf("\n[mapas da malha: curvatura e posição de uma esfera]\n");
    static Scene s;
    for (int inward = 0; inward < 2; inward++) {
        scene_init_empty(&s);
        int ob = scene_add_uv_sphere(&s, 64, 32, 1.0f, v3(0, 0, 0));
        Mesh* m = &s.meshes[s.objects[ob].mesh];
        if (inward)
            for (uint32_t f = 0; f < m->face_count; f++) { // reverse every face
                uint32_t st = m->face_start[f], n = m->face_size[f];
                for (uint32_t i = 0; i < n / 2; i++) {
                    uint32_t a = st + i, b = st + n - 1 - i, t = m->loops[a];
                    m->loops[a] = m->loops[b], m->loops[b] = t;
                    float u0 = m->uv[a][0], v0 = m->uv[a][1];
                    m->uv[a][0] = m->uv[b][0], m->uv[a][1] = m->uv[b][1];
                    m->uv[b][0] = u0, m->uv[b][1] = v0;
                }
            }
        mesh_set_smooth(m, true);
        mesh_rebuild(m);
        MeshMapSettings set;
        meshmaps_settings_default(&set);
        set.width = set.height = 128;
        set.curvature_scale = 0.2f;
        set.map_mask = (1u << MESHMAP_CURVATURE) | (1u << MESHMAP_POSITION) | (1u << MESHMAP_OPACITY);
        MeshMapSet maps = { 0 };
        char err[256] = "";
        bool ok = meshmaps_bake(&s, ob, &set, &maps, 0, err, sizeof err);
        CHECK(ok, "assou a esfera: %s", err);
        if (!ok) continue;
        double sum = 0.0;
        int n = 0, bad_p = 0;
        for (int y = 32; y < 96; y++) // away from the poles
            for (int x = 8; x < 120; x++) {
                if (*mm_px(&maps.map[MESHMAP_OPACITY], x, y) < 1.0f) continue;
                sum += *mm_px(&maps.map[MESHMAP_CURVATURE], x, y);
                n++;
                const float* p = mm_px(&maps.map[MESHMAP_POSITION], x, y);
                float r = sqrtf((p[0] * 2 - 1) * (p[0] * 2 - 1) + (p[1] * 2 - 1) * (p[1] * 2 - 1) + (p[2] * 2 - 1) * (p[2] * 2 - 1));
                if (fabsf(r - 1.0f) > 0.01f) bad_p++;
            }
        float c = n ? (float)(sum / n) : 0.0f;
        float expect = inward ? 0.5f - 0.5f * 0.2f * 2.0f * sqrtf(3.0f) : 0.5f + 0.5f * 0.2f * 2.0f * sqrtf(3.0f);
        printf("  curvatura %s: %.4f (esperada %.4f)\n", inward ? "por dentro" : "por fora", c, expect);
        CHECK(fabsf(c - expect) < 0.03f, "curvatura da esfera %s (%.4f, esperada %.4f)", inward ? "côncava" : "convexa", c, expect);
        if (!inward) CHECK(bad_p == 0, "posição normalizada na superfície da esfera (%d fora)", bad_p);
        meshmaps_free(&maps);
        scene_clear(&s);
    }
}

// Thickness of a plate of thickness t: E[min(t / cos, D)] / D over the cosine-weighted hemisphere.
static void test_mm_thickness(void) {
    printf("\n[mapas da malha: espessura de uma placa]\n");
    static Scene s;
    scene_init_empty(&s);
    int ob = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0));
    s.objects[ob].scale = v3(1, 1, 0.05f); // 2 x 2 x 0.1
    scene_update_world(&s);
    MeshMapSettings set;
    meshmaps_settings_default(&set);
    set.width = set.height = 128;
    set.ao_rays = 256;
    set.map_mask = (1u << MESHMAP_THICKNESS) | (1u << MESHMAP_WORLD_NORMAL) | (1u << MESHMAP_POSITION) | (1u << MESHMAP_OPACITY);
    MeshMapSet maps = { 0 };
    char err[256] = "";
    bool ok = meshmaps_bake(&s, ob, &set, &maps, 0, err, sizeof err);
    CHECK(ok, "assou a placa: %s", err);
    if (!ok) return;
    float diag = sqrtf(4 + 4 + 0.01f), D = 0.25f * diag, t = 0.1f;
    double ex = 0.0;
    for (int i = 0; i < 20000; i++) { // E over theta with pdf 2 cos sin
        float th = (i + 0.5f) / 20000.0f * 1.5707963f;
        ex += fminf(t / cosf(th), D) * 2.0f * cosf(th) * sinf(th) * (1.5707963f / 20000.0f);
    }
    ex /= D;
    double sum = 0.0;
    int n = 0;
    for (int y = 1; y < 127; y++)
        for (int x = 1; x < 127; x++) {
            const float* w = mm_px(&maps.map[MESHMAP_WORLD_NORMAL], x, y);
            const float* p = mm_px(&maps.map[MESHMAP_POSITION], x, y);
            if (w[2] < 0.99f || *mm_px(&maps.map[MESHMAP_OPACITY], x, y) < 1.0f) continue; // top face
            if (fabsf(p[0] - 0.5f) > 0.3f || fabsf(p[1] - 0.5f) > 0.3f) continue;          // its middle
            sum += *mm_px(&maps.map[MESHMAP_THICKNESS], x, y);
            n++;
        }
    float th = n ? (float)(sum / n) : -1.0f;
    printf("  espessura no meio da face de cima: %.4f (esperada %.4f, %d pixels)\n", th, (float)ex, n);
    CHECK(n > 50 && fabsf(th - (float)ex) < 0.02f, "espessura da placa (%.4f, esperada %.4f)", th, (float)ex);
    meshmaps_free(&maps);
    scene_clear(&s);
}

// Dilation: pixels up to `dilation` around the islands take the border's values, the rest stays neutral; the island
// itself does not change.
static void test_mm_dilation_udim_slot(void) {
    printf("\n[mapas da malha: dilação, UDIM, slot de material, ID, por nome, cancelar]\n");
    static Scene s;
    scene_init_empty(&s);
    float r[4] = { 0.25f, 0.25f, 0.75f, 0.75f };
    int lo = mm_grid(&s, "Ilha", 4, 0.0f, 1.0f, NULL, r);
    MeshMapSettings set;
    meshmaps_settings_default(&set);
    set.width = set.height = 64;
    set.dilation = 4;
    set.map_mask = (1u << MESHMAP_POSITION) | (1u << MESHMAP_OPACITY);
    MeshMapSet a = { 0 }, b = { 0 };
    char err[256] = "";
    bool ok = meshmaps_bake(&s, lo, &set, &a, 0, err, sizeof err);
    set.dilation = 0;
    ok = ok && meshmaps_bake(&s, lo, &set, &b, 0, err, sizeof err);
    CHECK(ok, "assou a ilha: %s", err);
    if (ok) {
        // island: pixels 16..47; at x = 13 (3 px out) the dilated value is the border's, at x = 8 neutral
        const float* in = mm_px(&a.map[MESHMAP_POSITION], 16, 30);
        const float* d3 = mm_px(&a.map[MESHMAP_POSITION], 13, 30);
        const float* d8 = mm_px(&a.map[MESHMAP_POSITION], 8, 30);
        CHECK(fabsf(d3[0] - in[0]) < 0.02f && fabsf(d3[1] - in[1]) < 0.02f, "dilação: 3 px fora tem o valor da borda (%.3f / %.3f)", d3[0], in[0]);
        CHECK(fabsf(d8[0] - 0.5f) < 1e-6f, "dilação: além da margem fica neutro (%.3f)", d8[0]);
        int changed = 0;
        for (int y = 16; y < 48; y++)
            for (int x = 16; x < 48; x++)
                if (fabsf(mm_px(&a.map[MESHMAP_POSITION], x, y)[0] - mm_px(&b.map[MESHMAP_POSITION], x, y)[0]) > 0) changed++;
        CHECK(changed == 0, "dilação não mexe na ilha (%d pixels)", changed);
        CHECK(*mm_px(&a.map[MESHMAP_OPACITY], 13, 30) == 0.0f && *mm_px(&a.map[MESHMAP_OPACITY], 30, 30) == 1.0f,
              "opacidade fora da ilha 0, dentro 1 (sem dilação)");
    }
    meshmaps_free(&a);
    meshmaps_free(&b);

    // UDIM: the island in tile 1002 (u in 1..2)
    float r2[4] = { 1.0f, 0.0f, 2.0f, 1.0f };
    int lu = mm_grid(&s, "Udim", 2, 3.0f, 1.0f, NULL, r2);
    set.map_mask = 1u << MESHMAP_OPACITY;
    set.uv_tile = 1002;
    ok = meshmaps_bake(&s, lu, &set, &a, 0, err, sizeof err);
    CHECK(ok && *mm_px(&a.map[MESHMAP_OPACITY], 32, 32) == 1.0f, "UDIM: a ilha no tile 1002 cobre o mapa do 1002");
    set.uv_tile = 1001;
    ok = meshmaps_bake(&s, lu, &set, &b, 0, err, sizeof err);
    CHECK(ok && *mm_px(&b.map[MESHMAP_OPACITY], 32, 32) == 0.0f, "UDIM: o tile 1001 fica vazio");
    meshmaps_free(&a);
    meshmaps_free(&b);
    set.uv_tile = 0;

    // Material slot: faces of the left half in slot 1
    int ls = mm_grid(&s, "Slots", 2, 5.0f, 1.0f, NULL, NULL);
    Mesh* m = &s.meshes[s.objects[ls].mesh];
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t l0 = m->face_start[f];
        if (m->uv[l0][0] < 0.49f) m->face_mat[f] = 1;
    }
    set.material_slot = 1;
    ok = meshmaps_bake(&s, ls, &set, &a, 0, err, sizeof err);
    CHECK(ok && *mm_px(&a.map[MESHMAP_OPACITY], 10, 32) == 1.0f && *mm_px(&a.map[MESHMAP_OPACITY], 54, 32) == 0.0f,
          "slot de material: só as faces do slot 1");
    meshmaps_free(&a);
    set.material_slot = -1;

    // ID by object, by name, and loose parts
    int base = mm_grid(&s, "Box_low", 2, 10.0f, 1.0f, NULL, NULL);
    s.objects[base].loc.z = 0.0f;
    int h1 = mm_grid(&s, "Box_high", 2, 10.0f, 1.0f, NULL, NULL);
    s.objects[h1].loc.z = 0.004f;
    int h2 = mm_grid(&s, "Other_high", 2, 10.0f, 1.0f, NULL, NULL);
    s.objects[h2].loc.z = 0.008f; // nearer the cage: it would win the projection if it were used
    scene_update_world(&s);
    set.map_mask = (1u << MESHMAP_HEIGHT) | (1u << MESHMAP_ID);
    set.high_objects[0] = h1, set.high_objects[1] = h2;
    set.high_count = 2;
    set.id_source = 1;
    set.match_by_name = false;
    ok = meshmaps_bake(&s, base, &set, &a, 0, err, sizeof err);
    set.match_by_name = true;
    ok = ok && meshmaps_bake(&s, base, &set, &b, 0, err, sizeof err);
    CHECK(ok, "assou com dois high: %s", err);
    if (ok) {
        float diag = sqrtf(2.0f), range = 0.01f * diag;
        float ha = *mm_px(&a.map[MESHMAP_HEIGHT], 32, 32), hb = *mm_px(&b.map[MESHMAP_HEIGHT], 32, 32);
        CHECK(fabsf(ha - (0.5f + 0.5f * 0.008f / range)) < 1e-3f, "sem nome: o high mais de fora ganha (%.4f)", ha);
        CHECK(fabsf(hb - (0.5f + 0.5f * 0.004f / range)) < 1e-3f, "por nome: só o Box_high (%.4f)", hb);
        const float* ia = mm_px(&a.map[MESHMAP_ID], 32, 32);
        const float* ib = mm_px(&b.map[MESHMAP_ID], 32, 32);
        CHECK(fabsf(ia[0] - ib[0]) + fabsf(ia[1] - ib[1]) + fabsf(ia[2] - ib[2]) > 0.05f, "ID por objeto: cores diferentes");
    }
    meshmaps_free(&a);
    meshmaps_free(&b);
    set.high_count = 0;
    set.match_by_name = false;

    // determinism and cancel
    set.map_mask = (1u << MESHMAP_AO) | (1u << MESHMAP_THICKNESS);
    set.ao_rays = 8;
    int sph = scene_add_uv_sphere(&s, 24, 12, 1.0f, v3(20, 0, 0));
    ok = meshmaps_bake(&s, sph, &set, &a, 0, err, sizeof err) && meshmaps_bake(&s, sph, &set, &b, 0, err, sizeof err);
    CHECK(ok && memcmp(a.map[MESHMAP_AO].data, b.map[MESHMAP_AO].data, sizeof(float) * 64 * 64) == 0,
          "duas vezes = o mesmo mapa (determinístico)");
    meshmaps_free(&a);
    meshmaps_free(&b);
    int task = task_begin(N_("Assando os mapas da malha"), TASK_CANCELLABLE);
    task_request_cancel(task);
    set.width = set.height = 512;
    ok = meshmaps_bake(&s, sph, &set, &a, task, err, sizeof err);
    CHECK(!ok && a.map[MESHMAP_AO].data == NULL, "cancelado: falso sem mapas (%s)", err);
    task_end(task);
    MeshMapSettings bad = set;
    bad.width = 4;
    CHECK(!meshmaps_bake(&s, sph, &bad, &a, 0, err, sizeof err) && err[0], "tamanho inválido recusado");
    CHECK(!meshmaps_bake(&s, 999, &set, &a, 0, err, sizeof err), "objeto inválido recusado");
    meshmaps_free(&a);
    scene_clear(&s);
}

// A reference of tools/meshmaps_ref.py: "w h ch" then one pixel per line, bottom row first. NULL when missing.
static float* mm_read_ref(const char* name, int* w, int* h, int* ch) {
    char path[1024];
    snprintf(path, sizeof path, "%s/tests/data/meshmaps/%s", TLENDER_SOURCE_DIR, name);
    FILE* f = fopen(path, "r");
    if (!f) return NULL;
    float* d = NULL;
    if (fscanf(f, "%d %d %d", w, h, ch) == 3 && *w > 0 && *h > 0 && *ch > 0 && *w * *h * *ch < (1 << 24)) {
        size_t n = (size_t)*w * *h * *ch;
        d = malloc(sizeof(float) * n);
        for (size_t k = 0; d && k < n; k++)
            if (fscanf(f, "%f", &d[k]) != 1) {
                free(d);
                d = NULL;
            }
    }
    fclose(f);
    return d;
}

// Against Cycles' bake (Blender 5.1): the relief's tangent-space normal map and the AO beside the wall.
static void test_mm_cycles(void) {
    printf("\n[mapas da malha: contra o bake do Cycles (Blender 5.1)]\n");
    int w, h, ch;
    float* ref = mm_read_ref("normal.txt", &w, &h, &ch);
    if (!ref) {
        printf("  (sem tests/data/meshmaps/normal.txt: rode tools/meshmaps_ref.py)\n");
        return;
    }
    static Scene s;
    empty_scene(&s);
    int lo = mm_grid(&s, "Low", 2, 0.0f, 2.0f, NULL, NULL);
    int hi = mm_grid(&s, "High", 200, -0.1f, 2.2f, mm_relief, NULL);
    mesh_set_smooth(&s.meshes[s.objects[hi].mesh], true);
    mesh_rebuild(&s.meshes[s.objects[hi].mesh]);
    MeshMapSettings set;
    meshmaps_settings_default(&set);
    set.width = w, set.height = h;
    set.antialiasing = 4; // Cycles: 16 samples per pixel
    set.high_objects[0] = hi;
    set.high_count = 1;
    set.dilation = 0;
    set.map_mask = 1u << MESHMAP_NORMAL;
    MeshMapSet maps = { 0 };
    char err[256] = "";
    if (meshmaps_bake(&s, lo, &set, &maps, 0, err, sizeof err) && ch == 3) {
        double sum = 0;
        float worst = 0;
        int n = 0;
        for (int y = 2; y < h - 2; y++)
            for (int x = 2; x < w - 2; x++) {
                const float* a = mm_px(&maps.map[MESHMAP_NORMAL], x, y);
                const float* b = ref + ((size_t)y * w + x) * 3;
                vec3 na = v3_norm(v3(a[0] * 2 - 1, a[1] * 2 - 1, a[2] * 2 - 1)), nb = v3_norm(v3(b[0] * 2 - 1, b[1] * 2 - 1, b[2] * 2 - 1));
                float ang = acosf(fminf(1.0f, v3_dot(na, nb))) * 57.29578f;
                sum += ang, worst = fmaxf(worst, ang), n++;
            }
        printf("  normal tangente contra o Cycles: média %.3f°, pior %.3f°\n", sum / n, worst);
        CHECK(sum / n < 0.3 && worst < 1.5f, "normal tangente = a do Cycles (média %.3f°, pior %.3f°)", sum / n, worst);
    }
    meshmaps_free(&maps);
    free(ref);
    scene_clear(&s);
    ref = mm_read_ref("ao.txt", &w, &h, &ch);
    if (ref) {
        double sum = 0;
        int n = 0;
        for (int y = 16; y < 48; y++)
            for (int x = 4; x < 24; x++) sum += ref[(size_t)y * w + x], n++;
        printf("  AO do Cycles junto da parede: %.4f (o Tlender: 0,5 ± 0,02, teste acima)\n", sum / n);
        CHECK(fabs(sum / n - 0.5) < 0.03, "o Cycles também dá 0,5 junto da parede (%.4f)", sum / n);
        free(ref);
    }
}

// CPU x GPU: the same rays (same directions), so AO / thickness / bent normal agree up to the intersection precision.
static void test_mm_gpu_parity(void) {
    printf("\n[mapas da malha: raios de AO e espessura na CPU x GPU]\n");
    if (!mmgpu_available()) {
        printf("  (sem GPU com ray query: pulado)\n");
        return;
    }
    static Scene s;
    scene_init_empty(&s);
    int ob = scene_add_primitive(&s, PRIM_TORUS, v3(0, 0, 0));
    mesh_set_smooth(&s.meshes[s.objects[ob].mesh], true);
    mesh_rebuild(&s.meshes[s.objects[ob].mesh]);
    scene_update_world(&s);
    MeshMapSettings set;
    meshmaps_settings_default(&set);
    set.width = set.height = 128;
    set.antialiasing = 2;
    set.ao_rays = 32;
    set.ao_distance = 0.0f; // unlimited: rays cross the hole
    set.map_mask = (1u << MESHMAP_AO) | (1u << MESHMAP_THICKNESS) | (1u << MESHMAP_BENT_NORMAL);
    MeshMapSet a = { 0 }, b = { 0 };
    char err[256] = "";
    set.cpu_rays = true;
    bool ok = meshmaps_bake(&s, ob, &set, &a, 0, err, sizeof err);
    set.cpu_rays = false;
    ok = ok && meshmaps_bake(&s, ob, &set, &b, 0, err, sizeof err);
    CHECK(ok, "assou o toro: %s", err);
    if (ok) {
        double dao = 0, dth = 0, mao_a = 0, mao_b = 0;
        float worst_b = 0;
        int n = 128 * 128;
        for (int k = 0; k < n; k++) {
            dao += fabsf(a.map[MESHMAP_AO].data[k] - b.map[MESHMAP_AO].data[k]);
            dth += fabsf(a.map[MESHMAP_THICKNESS].data[k] - b.map[MESHMAP_THICKNESS].data[k]);
            mao_a += a.map[MESHMAP_AO].data[k], mao_b += b.map[MESHMAP_AO].data[k];
            for (int c = 0; c < 3; c++)
                worst_b = fmaxf(worst_b, fabsf(a.map[MESHMAP_BENT_NORMAL].data[k * 3 + c] - b.map[MESHMAP_BENT_NORMAL].data[k * 3 + c]));
        }
        printf("  AO médio CPU %.4f GPU %.4f, diferença média AO %.5f espessura %.5f\n", mao_a / n, mao_b / n, dao / n, dth / n);
        CHECK(dao / n < 0.003 && fabs(mao_a - mao_b) / n < 0.001, "AO: CPU = GPU (diferença média %.5f)", dao / n);
        CHECK(dth / n < 0.003, "espessura: CPU = GPU (diferença média %.5f)", dth / n);
        (void)worst_b;
    }
    meshmaps_free(&a);
    meshmaps_free(&b);
    scene_clear(&s);
}

static void test_meshmaps_all(void) {
    test_mm_gpu_parity();
    test_mm_cycles();
    test_mm_plane();
    test_mm_relief();
    test_mm_ao_corner();
    test_mm_sphere();
    test_mm_thickness();
    test_mm_dilation_udim_slot();
}

// --- bench-bake: a high of ~5 M triangles (a sphere with noise) onto a low of ~50 k, 4K, every map ---

static float mm_bump(vec3 p) {
    return 0.02f * sinf(37.0f * p.x) * sinf(41.0f * p.y) * sinf(43.0f * p.z) + 0.01f * sinf(97.0f * (p.x + p.y));
}

static int bench_bake(int argc, char** argv) {
    int size = argc > 2 ? atoi(argv[2]) : 4096;
    float mtris = argc > 3 ? (float)atof(argv[3]) : 5.0f;
    int aa = argc > 4 ? atoi(argv[4]) : 1;
    if (size < 64) size = 4096;
    static Scene s;
    scene_init_empty(&s);
    double t0 = tl_time_seconds();
    // UV sphere: 2 * seg * (rings - 1) triangles with rings = seg / 2
    int seg = (int)sqrtf(mtris * 1e6f);
    int hi = scene_add_uv_sphere(&s, seg, seg / 2, 1.0f, v3(0, 0, 0));
    Mesh* hm = &s.meshes[s.objects[hi].mesh];
    for (uint32_t i = 0; i < hm->vert_count; i++) {
        vec3 p = hm->co[i], n = v3_norm(p);
        hm->co[i] = v3_add(p, v3_scale(n, mm_bump(n)));
    }
    mesh_set_smooth(hm, true);
    mesh_rebuild(hm);
    int lo = scene_add_uv_sphere(&s, 224, 112, 1.0f, v3(0, 0, 0));
    mesh_set_smooth(&s.meshes[s.objects[lo].mesh], true);
    mesh_rebuild(&s.meshes[s.objects[lo].mesh]);
    scene_update_world(&s);
    printf("bench-bake: high %u triângulos, low %u, %d px, AA %d (%.2f s para montar)\n", hm->tri_count,
           s.meshes[s.objects[lo].mesh].tri_count, size, aa, tl_time_seconds() - t0);
    MeshMapSettings set;
    meshmaps_settings_default(&set);
    set.width = set.height = size;
    set.antialiasing = aa;
    set.high_objects[0] = hi;
    set.high_count = 1;
    set.max_frontal = set.max_rear = 0.02f;
    struct {
        const char* name;
        unsigned mask;
    } runs[] = {
        { "normal + altura + posição + normal do mundo + ID + opacidade",
          (1u << MESHMAP_NORMAL) | (1u << MESHMAP_HEIGHT) | (1u << MESHMAP_POSITION) | (1u << MESHMAP_WORLD_NORMAL) |
              (1u << MESHMAP_ID) | (1u << MESHMAP_OPACITY) },
        { "curvatura", 1u << MESHMAP_CURVATURE },
        { "AO + normal curvada (64 raios)", (1u << MESHMAP_AO) | (1u << MESHMAP_BENT_NORMAL) },
        { "espessura (64 raios)", 1u << MESHMAP_THICKNESS },
        { "todos", (1u << MESHMAP_COUNT) - 1u },
    };
    for (int r = 0; r < (int)(sizeof runs / sizeof runs[0]); r++) {
        set.map_mask = runs[r].mask;
        MeshMapSet maps = { 0 };
        char err[256] = "";
        double t = tl_time_seconds();
        bool ok = meshmaps_bake(&s, lo, &set, &maps, 0, err, sizeof err);
        printf("  %-62s %8.2f s %s\n", runs[r].name, tl_time_seconds() - t, ok ? "" : err);
        meshmaps_free(&maps);
    }
    scene_clear(&s);
    return 0;
}

static int test_meshmaps_main(int argc, char** argv) {
    if (strcmp(argv[1], "bench-bake") == 0) return bench_bake(argc, argv);
    test_meshmaps_all();
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
