// The Real-Time engine's cluster LOD hierarchy (rt_lod.c), its quick final renders (rt_job_start_lent) and view modes,
// and the heavy scene of `rt-heavy-scene` / `bench-rt-heavy`: heavy sculpted meshes, rigs with meshes, node materials,
// many lights with reflections and a VDB. Included by test_core.c after test_realtime.c (its helpers and CHECK).

#include "rt_internal.h"

// A sculpted look: a sum of sines over a few octaves (no texture lookups, the same on every machine).
static float rh_noise(vec3 p) {
    float s = 0.0f, a = 1.0f, f = 1.0f;
    for (int o = 0; o < 5; o++) {
        s += a * sinf(p.x * 1.7f * f + 1.3f * (float)o) * sinf(p.y * 1.9f * f + 0.7f * (float)o) * sinf(p.z * 2.1f * f + 2.1f * (float)o);
        s += a * 0.5f * sinf((p.x + p.y * 0.7f - p.z * 0.4f) * 3.1f * f);
        a *= 0.5f;
        f *= 2.03f;
    }
    return s;
}

// A UV sphere pushed along its normals (a sculpture), smooth.
static int rh_statue(Scene* s, int seg, int rings, float r, float amp, vec3 at) {
    int o = scene_add_uv_sphere(s, seg, rings, r, at);
    Mesh* m = &s->meshes[s->objects[o].mesh];
    for (uint32_t v = 0; v < m->vert_count; v++) {
        vec3 p = m->co[v];
        vec3 n = v3_norm(p);
        m->co[v] = v3_add(p, v3_scale(n, amp * rh_noise(v3_scale(p, 1.0f / r))));
    }
    mesh_set_smooth(m, true);
    mesh_rebuild(m);
    return o;
}

// A terrain: an n x n grid of quads, size m wide, hills of `height`.
static int rh_terrain(Scene* s, int n, float size, float height, vec3 at) {
    int mi = scene_alloc_mesh(s);
    Mesh* m = &s->meshes[mi];
    for (int j = 0; j <= n; j++)
        for (int i = 0; i <= n; i++) {
            float x = ((float)i / (float)n - 0.5f) * size, y = ((float)j / (float)n - 0.5f) * size;
            float r2 = (x * x + y * y) / (size * size * 0.25f);
            float h = height * rh_noise(v3(x * 0.12f, y * 0.12f, 0.3f)) * fminf(r2 * 3.0f, 1.0f); // flat in the middle
            mesh_add_vert(m, v3(x, y, h));
        }
    for (int j = 0; j < n; j++)
        for (int i = 0; i < n; i++) {
            uint32_t a = (uint32_t)(j * (n + 1) + i);
            uint32_t f[4] = { a, a + 1, a + (uint32_t)n + 2, a + (uint32_t)n + 1 };
            mesh_add_face(m, f, 4);
        }
    mesh_set_smooth(m, true);
    mesh_rebuild(m);
    m->refcount = 1;
    Object* o = scene_new_object(s, OBJ_MESH, "Terreno", at);
    o->mesh = mi;
    return s->object_count - 1;
}

// The heavy scene: detail 1 for the benchmark and the app (~6 M triangles), 0 a small one for the tests.
static void rh_build(Scene* s, int detail) {
    scene_init_empty(s);
    bool big = detail > 0;
    int ter = rh_terrain(s, big ? 1200 : 160, 60.0f, 1.6f, v3(0, 0, 0));
    rt_slot(s, ter, scene_add_material_preset(s, MATPRESET_ROCK));
    // the sculptures
    struct { float x, y; int mat; } st[6] = { { -6, 2, -1 }, { -2, 6, -2 }, { 3, 6, -3 }, { 7, 2, MATPRESET_BRICK_WALL },
                                               { -4, -3, MATPRESET_COBBLESTONE }, { 5, -3, -4 } };
    for (int i = 0; i < 6; i++) {
        int o = rh_statue(s, big ? 640 : 96, big ? 320 : 48, 1.4f, 0.12f, v3(st[i].x, st[i].y, 1.6f));
        int m = st[i].mat == -1 ? rt_principled(s, "Ouro", 1.0f, 0.78f, 0.34f, 1.0f, 0.25f, 0.0f)
              : st[i].mat == -2 ? rt_principled(s, "Cromo", 0.95f, 0.95f, 0.95f, 1.0f, 0.04f, 0.0f)
              : st[i].mat == -3 ? rt_principled(s, "Vidro", 1.0f, 1.0f, 1.0f, 0.0f, 0.0f, 1.0f)
              : st[i].mat == -4 ? rt_principled(s, "Mármore", 0.9f, 0.88f, 0.84f, 0.0f, 0.18f, 0.0f)
                                : scene_add_material_preset(s, st[i].mat);
        rt_slot(s, o, m);
        char name[32];
        snprintf(name, sizeof name, "Escultura %d", i + 1);
        scene_rename_object(s, o, name);
    }
    // rocks scattered around
    for (int i = 0; i < (big ? 36 : 6); i++) {
        float a = (float)i * 2.399963f, rr = 9.0f + 6.0f * frac((float)i * 0.618f);
        int o = rh_statue(s, big ? 160 : 32, big ? 80 : 16, 0.5f + 0.4f * frac((float)i * 0.37f), 0.18f,
                          v3(rr * cosf(a), rr * sinf(a), 0.4f));
        rt_slot(s, o, scene_add_material_preset(s, MATPRESET_ROCK));
    }
    // a lava sphere (emissive: lights the scene, kept out of the LOD) and a mirror
    int lava = scene_add_uv_sphere(s, 48, 24, 0.6f, v3(0, 2.5f, 0.6f));
    rt_slot(s, lava, scene_add_material_preset(s, MATPRESET_LAVA));
    mesh_set_smooth(&s->meshes[s->objects[lava].mesh], true);
    int mirror = scene_add_primitive(s, PRIM_PLANE, v3(0, -1.0f, 0.02f));
    s->objects[mirror].scale = v3(2.5f, 2.5f, 1.0f);
    rt_slot(s, mirror, rt_principled(s, "Espelho", 0.97f, 0.97f, 0.97f, 1.0f, 0.02f, 0.0f));
    // characters: the 300-bone rig of bench-rig with its tube (armature deform, animated)
    for (int c = 0; c < 2; c++) {
        int mo = -1;
        int arm = rp_heavy_scene(s, big ? 128 : 32, big ? 1000 : 80, 4, &mo);
        s->objects[arm].loc = v3(c == 0 ? -10.0f : 10.0f, 8.0f, 0.0f);
        s->objects[arm].scale = v3(0.6f, 0.6f, 0.6f);
        scene_rename_object(s, arm, c == 0 ? "Rig A" : "Rig B");
        scene_rename_object(s, mo, c == 0 ? "Personagem A" : "Personagem B");
        rt_slot(s, mo, rt_principled(s, c == 0 ? "Pele" : "Tinta", c == 0 ? 0.8f : 0.2f, c == 0 ? 0.55f : 0.35f,
                                     c == 0 ? 0.45f : 0.75f, 0.0f, 0.35f, 0.0f));
        mesh_set_smooth(&s->meshes[s->objects[mo].mesh], true);
    }
    // smoke from a VDB of Blender's (the Real-Time engine shows volumes once session R2 joins)
    char vdb[1024];
    snprintf(vdb, sizeof vdb, "%s/tests/data/vdb/blender51_smoke_zip_16.vdb", TLENDER_SOURCE_DIR);
    int vol = scene_add_volume_object(s, VOL_SOURCE_FILE, vdb, v3(0, 10, 1.5f), v3(3, 3, 3));
    if (vol >= 0) scene_rename_object(s, vol, "Fumaça (VDB)");
    // lights: a sun, two softboxes, spots and a ring of colored points (MegaLights)
    int sun = scene_add_light(s, v3(5, -5, 12));
    s->objects[sun].light_type = LIGHT_SUN;
    s->objects[sun].light_power_w = 3.0f;
    s->objects[sun].light_color[0] = 1.0f, s->objects[sun].light_color[1] = 0.86f, s->objects[sun].light_color[2] = 0.7f;
    s->objects[sun].rot = v3(0.75f, 0.2f, 0.7f);
    for (int i = 0; i < 2; i++) {
        int a = scene_add_light(s, v3(i ? 6.0f : -6.0f, -6.0f, 5.0f));
        s->objects[a].light_type = LIGHT_AREA;
        s->objects[a].light_power_w = 600.0f;
        s->objects[a].light_size = 2.0f;
        s->objects[a].rot = v3(0.9f, 0.0f, i ? 0.6f : -0.6f);
    }
    for (int i = 0; i < 4; i++) {
        float a = (float)i * 1.5708f + 0.4f;
        int sp = scene_add_light(s, v3(8.0f * cosf(a), 8.0f * sinf(a), 6.0f));
        s->objects[sp].light_type = LIGHT_SPOT;
        s->objects[sp].light_power_w = 900.0f;
        s->objects[sp].light_spot_size = 0.7f;
        s->objects[sp].light_spot_blend = 0.3f;
        vec3 d = v3_norm(v3(-cosf(a), -sinf(a), -0.8f));
        s->objects[sp].rot = v3(acosf(-d.z), 0.0f, atan2f(d.y, d.x) + 1.5708f);
    }
    for (int i = 0; i < (big ? 40 : 10); i++) {
        float a = (float)i * 6.2831853f / (big ? 40.0f : 10.0f);
        int l = scene_add_light(s, v3(13.0f * cosf(a), 13.0f * sinf(a), 1.2f));
        s->objects[l].light_power_w = 80.0f;
        s->objects[l].light_radius = 0.15f;
        float* c = s->objects[l].light_color;
        c[0] = 0.5f + 0.5f * cosf(a), c[1] = 0.5f + 0.5f * cosf(a + 2.094f), c[2] = 0.5f + 0.5f * cosf(a + 4.189f);
    }
    int ci = scene_add_camera(s, v3(0, -24, 7.5f), v3(1.32f, 0, 0));
    s->objects[ci].cam_lens_mm = 32.0f;
    s->render.engine = RENDER_ENGINE_REALTIME;
    s->render.view_transform = VIEW_AGX;
    s->render.res_x = 1920;
    s->render.res_y = 1080;
    s->render.res_percent = 100;
    s->render.world_color[0] = 0.10f, s->render.world_color[1] = 0.13f, s->render.world_color[2] = 0.2f;
    s->frame_start = 1;
    s->frame_end = 96;
    scene_update_world(s);
    scene_evaluate(s, -1);
}

// --- the LOD hierarchy on the CPU -------------------------------------------------------

typedef struct RhCut {
    uint32_t tris;
    uint32_t border_edges; // edges of the cut used by one triangle only (a crack)
    double area;
} RhCut;

static double rh_lod_pixels(const float* in, float err, vec3 cam, float k) {
    vec3 c = v3(in[0], in[1], in[2]);
    float d = fmaxf(v3_len(v3_sub(cam, c)) - in[3], 0.01f);
    return err * k / d;
}

// The cut the GPU draws (rt_cull.comp) for a camera at `cam`, its triangles welded by position: a closed mesh's cut
// must stay closed.
static RhCut rh_cut(const RtCpuScene* c, const RtObj* ob, vec3 cam, float k, float thr) {
    RhCut r = { 0 };
    uint32_t cap = 1;
    while (cap < (ob->count + ob->lod_count) * 4u) cap <<= 1;
    uint64_t* key = malloc(sizeof(uint64_t) * cap);
    uint32_t* cnt = calloc(cap, sizeof(uint32_t));
    uint32_t vcap = cap;
    float* vpos = malloc(sizeof(float) * 3 * vcap);
    uint32_t* vtab = malloc(sizeof(uint32_t) * vcap);
    uint32_t nv = 0;
    memset(key, 0xff, sizeof(uint64_t) * cap);
    memset(vtab, 0xff, sizeof(uint32_t) * vcap);
    for (uint32_t q = ob->cl_first; q < ob->cl_first + ob->cl_count; q++) {
        const float* in = c->lodinfo + (size_t)q * RT_LOD_INFO;
        bool sel = (in[4] <= 0.0f || rh_lod_pixels(in, in[4], cam, k) <= thr) &&
                   (in[9] >= 1e29f || rh_lod_pixels(in + 5, in[9], cam, k) > thr);
        if (!sel) continue;
        uint32_t f = c->clusters[q * 8 + 6], n = c->clusters[q * 8 + 7];
        for (uint32_t t = f; t < f + n; t++) {
            uint32_t vid[3];
            const float* p = c->verts + (size_t)t * 9;
            for (int s = 0; s < 3; s++) {
                uint32_t b[3];
                memcpy(b, p + s * 3, sizeof b);
                uint32_t h = (b[0] * 73856093u) ^ (b[1] * 19349663u) ^ (b[2] * 83492791u), at = h & (vcap - 1);
                while (vtab[at] != UINT32_MAX && memcmp(&vpos[vtab[at] * 3], p + s * 3, 12) != 0) at = (at + 1) & (vcap - 1);
                if (vtab[at] == UINT32_MAX) {
                    vtab[at] = nv;
                    memcpy(&vpos[nv * 3], p + s * 3, 12);
                    nv++;
                }
                vid[s] = vtab[at];
            }
            vec3 e1 = v3(p[3] - p[0], p[4] - p[1], p[5] - p[2]), e2 = v3(p[6] - p[0], p[7] - p[1], p[8] - p[2]);
            r.area += 0.5 * v3_len(v3_cross(e1, e2));
            r.tris++;
            for (int s = 0; s < 3; s++) {
                uint32_t a = vid[s], b = vid[(s + 1) % 3];
                uint64_t kk = a < b ? ((uint64_t)a << 32 | b) : ((uint64_t)b << 32 | a);
                uint32_t at = (uint32_t)((kk * 0x9e3779b97f4a7c15ull) >> 40) & (cap - 1);
                while (key[at] != UINT64_MAX && key[at] != kk) at = (at + 1) & (cap - 1);
                key[at] = kk;
                cnt[at]++;
            }
        }
    }
    for (uint32_t i = 0; i < cap; i++)
        if (key[i] != UINT64_MAX && cnt[i] == 1) r.border_edges++;
    free(key), free(cnt), free(vpos), free(vtab);
    return r;
}

static void test_rtlod_cpu(void) {
    static Scene s;
    scene_init_empty(&s);
    int o = rh_statue(&s, 256, 128, 1.0f, 0.08f, v3(0, 0, 0)); // 65 k triangles, closed
    rh_statue(&s, 16, 8, 0.3f, 0.0f, v3(3, 0, 0)); // no levels, its triangles after the statue's leaves
    int ci = scene_add_camera(&s, v3(0, -6, 0), v3(1.5708f, 0, 0));
    (void)ci;
    scene_update_world(&s);
    RenderCamera cam;
    render_camera_from_scene(&s, render_find_camera(&s), 640, 360, &cam);
    RtCpuScene c;
    char err[256] = "";
    double t0 = tl_time_seconds();
    bool ok = rt_cpu_scene_build(&s, &cam, &c, err, sizeof err);
    double ms = (tl_time_seconds() - t0) * 1000.0;
    CHECK(ok, "LOD: cena convertida");
    if (!ok) {
        scene_clear(&s);
        return;
    }
    const RtObj* ob = &c.obj[o];
    printf("  LOD: %u triângulos, %d níveis, +%u triângulos grossos (%.0f%%), %u clusters, hierarquia em %.0f ms (conversão %.0f ms)\n",
           ob->count, ob->lod_levels, ob->lod_count, 100.0 * ob->lod_count / (double)ob->count, ob->cl_count, c.lod_ms, ms);
    CHECK(ob->lod_levels >= 5, "LOD: a esfera de 65 mil triângulos tem 5 níveis ou mais");
    CHECK(ob->lod_count > ob->count / 2 && ob->lod_count < ob->count * 2, "LOD: os triângulos grossos somam cerca de um nível inteiro");
    CHECK(ob->perm != NULL && c.nlod == ob->lod_count, "LOD: triângulos reordenados e a faixa dos grossos");
    // monotonic: every cluster's own error and sphere fit inside its parent's
    bool mono = true, refs = true;
    for (uint32_t q = ob->cl_first; q < ob->cl_first + ob->cl_count; q++) {
        const float* in = c.lodinfo + (size_t)q * RT_LOD_INFO;
        if (in[9] < 1e29f) {
            float d = v3_len(v3_sub(v3(in[0], in[1], in[2]), v3(in[5], in[6], in[7])));
            if (in[9] < in[4] || d + in[3] > in[8] * 1.001f + 1e-5f) mono = false;
        }
    }
    for (uint32_t q = 0; q < ob->lod_count * 3 && ob->lod_src; q++)
        if (ob->lod_src[q] >= ob->count * 3) refs = false;
    CHECK(mono, "LOD: erro e esfera do pai contêm os dos filhos (corte monotônico)");
    CHECK(refs, "LOD: os cantos dos triângulos grossos são cantos da malha (deformam igual)");
    // the shaders find a triangle's cluster by a binary search over the clusters in triangle order (RT_LOD_ORDER): the
    // statue's coarse clusters sit next to its leaves, before the next object's
    bool found = true;
    for (uint32_t t = 0; t < c.ntris; t += 7) {
        uint32_t lo = 0, hi = c.nclusters - 1;
        while (lo < hi) {
            uint32_t mid = (lo + hi + 1) / 2, q;
            memcpy(&q, &c.lodinfo[(size_t)mid * RT_LOD_INFO + RT_LOD_ORDER], sizeof q);
            if (c.clusters[q * 8 + 6] <= t) lo = mid;
            else hi = mid - 1;
        }
        uint32_t q;
        memcpy(&q, &c.lodinfo[(size_t)lo * RT_LOD_INFO + RT_LOD_ORDER], sizeof q);
        if (t < c.clusters[q * 8 + 6] || t >= c.clusters[q * 8 + 6] + c.clusters[q * 8 + 7]) found = false;
    }
    CHECK(found, "LOD: a busca dos shaders acha o cluster de cada triângulo (a ordem dos clusters)");
    // the cut: closed at every distance, fewer triangles far away, the same surface
    float k = (float)cam.height / (2.0f * cam.half_h);
    double area0 = 0.0;
    uint32_t prev = UINT32_MAX;
    bool closed = true, fewer = true, same_area = true;
    float dists[5] = { 1.6f, 4.0f, 12.0f, 40.0f, 200.0f };
    for (int i = 0; i < 5; i++) {
        RhCut cut = rh_cut(&c, ob, v3(0, -dists[i], 0.3f), k, 1.0f);
        if (i == 0) area0 = cut.area;
        printf("    câmera a %.0f m: %u triângulos, %u arestas de borda, área %.4f\n", dists[i], cut.tris, cut.border_edges, cut.area);
        if (cut.border_edges != 0) closed = false;
        if (cut.tris > prev) fewer = false;
        if (fabs(cut.area - area0) > 0.03 * area0) same_area = false;
        prev = cut.tris;
    }
    RhCut far = rh_cut(&c, ob, v3(0, -200, 0), k, 1.0f);
    CHECK(closed, "LOD: o corte fica fechado (sem rachaduras) em toda distância");
    CHECK(fewer, "LOD: mais longe, menos triângulos");
    CHECK(same_area, "LOD: a área da superfície se mantém (3%%)");
    CHECK(far.tris < ob->count / 20, "LOD: a 200 m, menos de 5%% dos triângulos");
    rt_cpu_scene_free(&c);
    scene_clear(&s);
}

// --- on the GPU ------------------------------------------------------------------------------

static RtView* rh_view(Scene* s, RenderCamera* cam, int w, int h, RtFrameParams* fp) {
    char err[256] = "";
    render_camera_from_scene(s, render_find_camera(s), w, h, cam);
    RtView* v = rt_view_create(&g_gpu, err, sizeof err);
    if (!v || !rt_view_set_scene(v, s, cam, err, sizeof err)) {
        printf("  rt_view: %s\n", err);
        rt_view_free(v);
        return NULL;
    }
    memset(fp, 0, sizeof *fp);
    fp->cam = *cam;
    fp->set = s->render.rt;
    fp->view = render_color_view(&s->render);
    fp->final = true;
    fp->warmup = 4;
    return v;
}

static void rh_frames(RtView* v, RtFrameParams* fp, int n, float* out) {
    for (int i = 0; i < n; i++) rt_view_frame(v, fp);
    rt_view_wait(v);
    if (out) rt_view_read_hdr(v, out);
}

static void test_rtlod_gpu(void) {
    static Scene s;
    rt_build_studio(&s, 320, 180);
    // the studio's sphere as a dense sculpture (LOD) and a dense terrain floor
    int st = rh_statue(&s, 384, 192, 0.9f, 0.06f, v3(0.6f, 0.4f, 0.9f));
    rt_slot(&s, st, rt_principled(&s, "Mármore", 0.85f, 0.82f, 0.78f, 0.0f, 0.3f, 0.0f));
    scene_evaluate(&s, -1);
    int w = 320, h = 180;
    size_t px = (size_t)w * h;
    float* a = malloc(px * 12);
    float* b = malloc(px * 12);
    float* p = malloc(px * 12);
    RenderCamera cam;
    RtFrameParams fp;
    RtView* v = rh_view(&s, &cam, w, h, &fp);
    CHECK(v != NULL, "LOD na GPU: vista criada");
    if (!v) {
        free(a), free(b), free(p);
        scene_clear(&s);
        return;
    }
    rt_wait_modules();
    fp.set.final_frames = 64;
    rh_frames(v, &fp, 96, a);
    RtStats st1;
    rt_view_stats(v, &st1);
    fp.set.nanite = 0; // the leaves only (the meshes themselves), in this view: what it draws
    rh_frames(v, &fp, 8, NULL);
    RtStats st0;
    rt_view_stats(v, &st0);
    fp.set.nanite = 1;
    s.render.rt.nanite = 0; // and the image of a scene converted without levels (the engine before them)
    RenderCamera cam0;
    RtFrameParams fp0;
    RtView* v0 = rh_view(&s, &cam0, w, h, &fp0);
    s.render.rt.nanite = 1;
    if (v0) {
        fp0.set.final_frames = 64;
        rh_frames(v0, &fp0, 96, b);
        rt_view_free(v0);
    }
    double ma = rt_mean(a, px), mb = rt_mean(b, px);
    double be = rt_block_error(a, b, w, h, 8, 0.02);
    printf("  LOD na GPU: %u triângulos desenhados com LOD x %u sem (%u na cena, %d objetos com níveis); média %.4f x %.4f, blocos 8x8 %.2f%%\n",
           st1.drawn_triangles, st0.drawn_triangles, st1.triangles, st1.lod_objects, ma, mb, be * 100.0);
    CHECK(st1.lod_objects >= 1, "LOD na GPU: a escultura ganhou níveis");
    CHECK(st1.drawn_triangles < st0.drawn_triangles, "LOD na GPU: com níveis, menos triângulos desenhados");
    CHECK(fabs(ma - mb) / mb < 0.03 && be < 0.04, "LOD na GPU: a imagem com níveis perto da da malha inteira (média 3%%, blocos 4%%)");
    // the path tracer on the same scene
    s.render.engine = RENDER_ENGINE_RT;
    s.render.samples = 512;
    s.render.res_x = w, s.render.res_y = h, s.render.res_percent = 100;
    char err[256] = "";
    GpuRenderJob* job = gpu_render_start(&g_gpu, &s, err, sizeof err);
    if (job) {
        gpu_render_wait(job);
        gpu_render_read(job, p, NULL, NULL);
        gpu_render_free(job);
        double mp = rt_mean(p, px), bp = rt_block_error(a, p, w, h, 8, 0.02);
        printf("  LOD contra o path tracer: média %.4f x %.4f (%.2f%%), blocos 8x8 %.2f%%\n", ma, mp, fabs(ma - mp) / mp * 100.0, bp * 100.0);
        CHECK(fabs(ma - mp) / mp < 0.03 && bp < 0.06, "LOD contra o path tracer (média 3%%, blocos 6%%)");
    }
    s.render.engine = RENDER_ENGINE_REALTIME;
    if (getenv("TLENDER_RT_PNG")) {
        rt_save_png("rtlod_on.png", a, w, h);
        rt_save_png("rtlod_off.png", b, w, h);
        rt_save_png("rtlod_pt.png", p, w, h);
    }
    // the view modes write something different from the image, and don't break the next frames
    fp.set.nanite = 1;
    fp.final = false;
    bool modes_ok = true;
    uint8_t* lit = malloc(px * 4);
    uint8_t* dbg = malloc(px * 4);
    rh_frames(v, &fp, 4, NULL);
    rt_view_read_ldr(v, lit);
    for (int m = RT_VIEW_LIGHTING_ONLY; m < RT_VIEW_COUNT; m++) {
        fp.view_mode = m;
        rh_frames(v, &fp, 3, NULL);
        rt_view_read_ldr(v, dbg);
        double diff = 0.0;
        for (size_t i = 0; i < px * 4; i++) diff += abs((int)dbg[i] - (int)lit[i]);
        diff /= (double)(px * 4);
        if (diff < 0.5) {
            printf("    modo %d igual à imagem (%.2f)\n", m, diff);
            modes_ok = false;
        }
    }
    fp.view_mode = RT_VIEW_LIT;
    CHECK(modes_ok, "modos de visualização: cada um mostra outra coisa");
    free(lit);
    free(dbg);
    rt_view_free(v);
    free(a), free(b), free(p);
    scene_clear(&s);
}

// A rigged tube with LOD levels deforming: its image against the scene converted again at each pose (the coarse
// triangles follow the GPU skinning through the same corners).
static void test_rtlod_skinned(void) {
    static Scene s;
    rt_build_studio(&s, 320, 180);
    int mo = -1;
    int arm = rp_heavy_scene(&s, 64, 160, 4, &mo); // 20 k triangles: levels
    s.objects[arm].scale = v3(0.25f, 0.25f, 0.25f);
    s.objects[arm].loc = v3(-0.8f, 0.6f, 0.0f);
    mesh_set_smooth(&s.meshes[s.objects[mo].mesh], true);
    scene_evaluate(&s, -1);
    RenderCamera cam;
    RtFrameParams fp;
    RtView* v = rh_view(&s, &cam, 320, 180, &fp);
    CHECK(v != NULL, "LOD com armature: vista criada");
    if (!v) {
        scene_clear(&s);
        return;
    }
    RtStats st;
    rt_view_stats(v, &st);
    CHECK(st.lod_objects >= 1, "LOD com armature: o tubo ganhou níveis");
    double worst = 0.0;
    int rebuilt = 0;
    for (int f = 1; f <= 3; f++) {
        anim_evaluate_scene(&s, (float)(1 + f * 8));
        scene_evaluate(&s, -1);
        RtSyncInfo si;
        char err[128] = "";
        rt_view_sync(v, &s, &cam, &si, err, sizeof err);
        rebuilt += si.rebuilt;
        double e = rt_vs_fresh(v, &s, &cam, &fp, 48, NULL);
        if (e > worst) worst = e;
    }
    printf("  LOD com armature: %d conversões em 3 poses, contra a cena convertida de novo blocos %.2f%%\n", rebuilt, worst * 100.0);
    CHECK(rebuilt == 0, "LOD com armature: a pose atualiza no lugar (sem converter)");
    CHECK(worst < 0.03, "LOD com armature: igual à cena convertida de novo (blocos 3%%)");
    rt_view_free(v);
    scene_clear(&s);
}

// The quick final render: a view lends its converted scene (and its warm cache); the image is the cold one's, and the
// lender gets it back.
static void test_rt_lent_final(void) {
    static Scene s;
    rt_build_studio(&s, 320, 180);
    s.render.rt.final_frames = 32;
    scene_evaluate(&s, -1);
    size_t px = 320 * 180;
    float* a = malloc(px * 12);
    float* b = malloc(px * 12);
    char err[256] = "";
    double tcold = 0.0;
    rt_render_final(&s, a, &tcold);
    RenderCamera cam;
    RtFrameParams fp;
    RtView* lender = rh_view(&s, &cam, 320, 180, &fp);
    if (!lender) {
        free(a), free(b);
        scene_clear(&s);
        return;
    }
    fp.final = false;
    rh_frames(lender, &fp, 8, NULL);
    RtJob* j = rt_job_start_lent(&g_gpu, &s, NULL, lender, err, sizeof err);
    CHECK(j && rt_view_lent(lender) && !rt_view_has_scene(lender), "F12 emprestado: a cena foi para o render final");
    if (j) {
        while (rt_job_step(j)) {
        }
        RenderStatus rs;
        rt_job_status(j, &rs);
        rt_job_read(j, b, NULL, NULL);
        CHECK(!rt_view_lent(lender) && rt_view_has_scene(lender), "F12 emprestado: a cena voltou para a vista");
        double ma = rt_mean(a, px), mb = rt_mean(b, px), be = rt_block_error(b, a, 320, 180, 8, 0.02);
        printf("  F12 emprestado: %.2f s (frio %.2f s); média %.4f x %.4f, blocos 8x8 %.2f%%\n", rs.elapsed, tcold, mb, ma, be * 100.0);
        CHECK(fabs(ma - mb) / ma < 0.01 && be < 0.03, "F12 emprestado: a mesma imagem do F12 frio");
        rt_job_free(j);
    }
    fp.final = false;
    rh_frames(lender, &fp, 4, NULL);
    RtStats st;
    rt_view_stats(lender, &st);
    CHECK(st.gpu_ms > 0.0, "F12 emprestado: a vista continua renderizando depois");
    // a view freed while its scene is lent: the job stops, nothing leaks or crashes
    j = rt_job_start_lent(&g_gpu, &s, NULL, lender, err, sizeof err);
    rt_view_free(lender);
    if (j) {
        while (rt_job_step(j)) {
        }
        RenderStatus rs;
        rt_job_status(j, &rs);
        CHECK(rs.cancelled, "F12 emprestado: a vista liberada no meio cancela o render");
        rt_job_free(j);
    }
    free(a), free(b);
    scene_clear(&s);
}

static void test_rt_heavy_file(void) {
    static Scene s, b;
    rt_build_studio(&s, 64, 64);
    s.render.rt.nanite = 0;
    s.render.rt.nanite_error = 2.5f;
    s.render.rt.final_percent = 60;
    View3D v;
    view3d_init(&v);
    v.shade.rt_view = RT_VIEW_NANITE_CLUSTERS;
    const char* path = "rt_lod_v83.tlend";
    char err[256] = "";
    bool ok = scene_save_file(&s, &v, path, err, sizeof err);
    View3D v2;
    view3d_init(&v2);
    ok = ok && scene_load_file(&b, &v2, path, err, sizeof err);
    CHECK(ok && b.render.rt.nanite == 0 && b.render.rt.nanite_error == 2.5f && b.render.rt.final_percent == 60,
          ".tlend v83: os ajustes do Nanite e a resolução do render final");
    CHECK(ok && v2.shade.rt_view == RT_VIEW_NANITE_CLUSTERS, ".tlend: o modo de visualização da vista");
    remove(path);
    scene_clear(&s);
    scene_clear(&b);
}

static void test_rt_heavy_all(void) {
    printf("[tempo real: Nanite, F12 rápido, modos de visualização]\n");
    test_rtlod_cpu();
    test_rt_heavy_file();
    if (!g_gpu_ok) return;
    rt_test_device();
    test_rtlod_gpu();
    test_rtlod_skinned();
    test_rt_lent_final();
}

// `tlender_tests rt-heavy-scene <arquivo.tlend>`: the heavy scene for the app.
static int rt_heavy_scene_file(const char* path, int detail) {
    static Scene s;
    rh_build(&s, detail);
    SceneStats st = scene_stats(&s);
    View3D v;
    view3d_init(&v);
    v.shading = getenv("TLENDER_RT_HEAVY_SOLID") ? VP_SOLID : VP_RENDERED; // Solid: the file to try the first F12 with no Rendered viewport (M8a)
    v.target = v3(0, 2, 1.5f);
    v.dist = 22.0f;
    char err[256] = "";
    bool ok = scene_save_file(&s, &v, path, err, sizeof err);
    printf(ok ? "cena gravada: %s (%d objetos, %u triângulos)\n" : "erro: %s\n", ok ? path : err, st.objects, st.tris);
    scene_clear(&s);
    return ok ? 0 : 1;
}

// `tlender_tests bench-rt-heavy [quadros]`: the heavy scene in the engine: conversion (with the LOD hierarchy), the
// viewport orbiting with and without LOD, at 100% and with the TSR from 50%, the animation playing, and the final render
// cold and lent.
static int bench_rt_heavy(int frames) {
    static Scene s;
    double t0 = tl_time_seconds();
    rh_build(&s, 1);
    SceneStats sst = scene_stats(&s);
    printf("cena: %d objetos, %u triângulos (feita em %.1f s)\n", sst.objects, sst.tris, tl_time_seconds() - t0);
    char err[256] = "";
    g_gpu_ok = test_gpu_device(err, sizeof err);
    if (!g_gpu_ok) {
        printf("sem GPU: %s\n", err);
        return 1;
    }
    rt_test_device();
    rt_wait_modules();
    RenderCamera cam;
    render_camera_from_scene(&s, render_find_camera(&s), 1920, 1080, &cam);
    RtView* v = rt_view_create(&g_gpu, err, sizeof err);
    if (!v || !rt_view_set_scene(v, &s, &cam, err, sizeof err)) {
        printf("erro: %s\n", err);
        return 1;
    }
    RtStats st;
    rt_view_stats(v, &st);
    printf("convertida em %.0f ms (render_scene_build %.0f, LOD %.0f, materiais %.0f, GPU %.0f): %u triângulos (+%u grossos), %d objetos com níveis, %u clusters\n",
           st.scene_ms, st.scene_build_ms, st.lod_ms, st.scene_mat_ms - st.lod_ms, st.scene_gpu_ms, st.triangles - st.lod_triangles,
           st.lod_triangles, st.lod_objects, st.clusters);
    RtFrameParams fp;
    memset(&fp, 0, sizeof fp);
    fp.cam = cam;
    fp.set = s.render.rt;
    fp.view = render_color_view(&s.render);
    for (int i = 0; i < 40; i++) rt_view_frame(v, &fp); // the shading modules this scene asks for
    while (rt_device_compiling(&g_gpu)) tl_sleep_seconds(0.05);
    struct { const char* name; int nanite, pct; } passes[3] = { { "com Nanite, 1920x1080", 1, 100 },
                                                                 { "sem Nanite, 1920x1080", 0, 100 },
                                                                 { "com Nanite, interna 960x540 + TSR", 1, 50 } };
    for (int pass = 0; pass < 3; pass++) {
        fp.set.nanite = passes[pass].nanite;
        fp.internal_w = passes[pass].pct < 100 ? 960 : 0;
        fp.internal_h = passes[pass].pct < 100 ? 540 : 0;
        for (int i = 0; i < 10; i++) rt_view_frame(v, &fp);
        rt_view_wait(v);
        double gsum = 0.0, psum[5] = { 0 };
        uint64_t tris = 0;
        int gn = 0;
        double ts = tl_time_seconds();
        for (int i = 0; i < frames; i++) {
            float a = 0.004f * (float)i;
            vec3 off = cam.pos;
            fp.cam.pos = v3(off.x * cosf(a) - off.y * sinf(a), off.x * sinf(a) + off.y * cosf(a), off.z);
            fp.cam.fwd = v3_norm(v3_sub(v3(0, 2, 1), fp.cam.pos));
            fp.cam.right = v3_norm(v3_cross(fp.cam.fwd, v3(0, 0, 1)));
            fp.cam.up = v3_cross(fp.cam.right, fp.cam.fwd);
            rt_view_frame(v, &fp);
            rt_view_stats(v, &st);
            if (i >= 2 && st.gpu_ms > 0.0) {
                gsum += st.gpu_ms;
                for (int k = 0; k < 5; k++) psum[k] += st.pass_ms[k];
                tris += st.drawn_triangles;
                gn++;
            }
        }
        rt_view_wait(v);
        double el = tl_time_seconds() - ts;
        printf("BENCH heavy %s: %.2f ms/quadro de GPU (%.0f FPS pela GPU), %.1f FPS no relógio, %.2f M triângulos desenhados\n",
               passes[pass].name, gn ? gsum / gn : 0.0, gn ? 1000.0 / (gsum / gn) : 0.0, frames / el, gn ? (double)tris / gn / 1e6 : 0.0);
        if (gn)
            printf("      visibilidade %.2f, shading %.2f, cache + denoiser %.2f, TSR %.2f, pós %.2f ms\n", psum[0] / gn, psum[1] / gn,
                   psum[2] / gn, psum[3] / gn, psum[4] / gn);
    }
    // the animation playing (the two rigs, 300 bones each): update and frame
    fp.set.nanite = 1;
    fp.internal_w = fp.internal_h = 0;
    fp.cam = cam;
    {
        double tu = 0.0, gsum = 0.0;
        int gn = 0, conv = 0;
        double ts = tl_time_seconds();
        for (int f = 0; f < frames; f++) {
            anim_evaluate_scene(&s, (float)(1 + f % 96));
            scene_evaluate(&s, -1);
            double t1 = tl_time_seconds();
            RtSyncInfo si;
            rt_view_sync(v, &s, &cam, &si, err, sizeof err);
            tu += tl_time_seconds() - t1;
            conv += si.rebuilt;
            rt_view_frame(v, &fp);
            rt_view_stats(v, &st);
            if (f >= 2 && st.gpu_ms > 0.0) gsum += st.gpu_ms, gn++;
        }
        rt_view_wait(v);
        double el = tl_time_seconds() - ts;
        printf("BENCH heavy animação: %.1f FPS no relógio, %.2f ms de GPU, atualização do motor %.2f ms/quadro, %d conversões\n",
               frames / el, gn ? gsum / gn : 0.0, tu * 1000.0 / frames, conv);
    }
    // the final render: cold (converts), and lent by the view (its scene and cache)
    s.render.rt.final_frames = 64;
    int w = 1920, h = 1080;
    float* img = malloc((size_t)w * h * 12);
    double tcold = 0.0;
    rt_render_final(&s, img, &tcold);
    RtJob* j = rt_job_start_lent(&g_gpu, &s, NULL, v, err, sizeof err);
    double tl = 0.0;
    if (j) {
        while (rt_job_step(j)) {
        }
        RenderStatus rs;
        rt_job_status(j, &rs);
        tl = rs.elapsed;
        rt_job_read(j, img, NULL, NULL);
        rt_job_free(j);
    }
    s.render.rt.final_frames = 24;
    s.render.rt.final_percent = 67;
    j = rt_job_start_lent(&g_gpu, &s, NULL, v, err, sizeof err);
    double tq = 0.0;
    if (j) {
        while (rt_job_step(j)) {
        }
        RenderStatus rs;
        rt_job_status(j, &rs);
        tq = rs.elapsed;
        rt_job_read(j, img, NULL, NULL);
        rt_job_free(j);
        if (getenv("TLENDER_RT_PNG")) rt_save_png("rt_heavy_final_quick.png", img, w, h);
    }
    printf("BENCH heavy F12 64 quadros: frio %.2f s, emprestado %.2f s; 24 quadros a 67%% + TSR emprestado %.2f s\n", tcold, tl, tq);
    free(img);
    rt_view_free(v);
    rt_device_release(&g_gpu);
    gpu_device_destroy(&g_gpu);
    scene_clear(&s);
    return 0;
}
