// S11: fire as a light source in the Real-Time engine (fire_light.h, rt_scene.c, rt_sync.c), volumes lit by several
// lights in the viewport (renderer_volume.c), and the parity of the fire's light on a character between the engines.
// Included by test_core.c after test_f2_mbsim.c (mbs_write_box's helpers are not used here) and test_realtime.c
// (rt_test_device, rt_mean, rt_save_png, add_camera). `tlender_tests firelight`; `tlender_tests bench-firelight`.

// --- The clustering ------------------------------------------------------------------------------------------------------

static void test_firelight_cluster(void) {
    printf("-- S11: a emissão resumida em luzes (agrupamento)\n");
    // two balls of emission: 400 samples around (0, 0, 1) emitting red, 100 around (3, 0, 1) emitting green
    enum { N = 500 };
    static vec3 pos[N], rgb[N];
    uint32_t rng = 12345u;
    for (int i = 0; i < N; i++) {
        float r[3];
        for (int a = 0; a < 3; a++) {
            rng = rng * 1664525u + 1013904223u;
            r[a] = (float)(rng >> 8) / 16777215.0f - 0.5f;
        }
        bool first = i < 400;
        pos[i] = v3((first ? 0.0f : 3.0f) + 0.4f * r[0], 0.4f * r[1], 1.0f + 0.4f * r[2]);
        rgb[i] = first ? v3(0.01f, 0.0f, 0.0f) : v3(0.0f, 0.02f, 0.0f);
    }
    FireLight out[FIRE_LIGHT_MAX];
    int n = fire_lights_cluster(pos, rgb, N, 2, 0.01f, 7, out);
    CHECK(n == 2, "duas bolas de emissão viram duas luzes (%d)", n);
    if (n == 2) {
        const FireLight* a = out[0].pos.x < 1.5f ? &out[0] : &out[1];
        const FireLight* b = out[0].pos.x < 1.5f ? &out[1] : &out[0];
        CHECK(v3_len(v3_sub(a->pos, v3(0, 0, 1))) < 0.05f && v3_len(v3_sub(b->pos, v3(3, 0, 1))) < 0.08f,
              "cada luz no centro da sua bola (%.3f %.3f %.3f e %.3f %.3f %.3f)", a->pos.x, a->pos.y, a->pos.z, b->pos.x, b->pos.y, b->pos.z);
        CHECK(fabsf(a->intensity.x - 4.0f) < 1e-3f && a->intensity.y == 0.0f && fabsf(b->intensity.y - 2.0f) < 1e-3f && b->intensity.x == 0.0f,
              "a intensidade de cada luz é a soma da emissão da bola (%.3f vermelho, %.3f verde)", a->intensity.x, b->intensity.y);
        CHECK(a->radius > 0.1f && a->radius < 0.3f && a->object == 7, "o raio é o espalhamento da bola (%.3f m)", a->radius);
    }
    n = fire_lights_cluster(pos, rgb, N, 1, 0.01f, 0, out);
    // (weighted by luminance: 400 x 0.01 red against 100 x 0.02 green puts the center at x = 1.88)
    CHECK(n == 1 && fabsf(out[0].intensity.x - 4.0f) < 1e-3f && fabsf(out[0].intensity.y - 2.0f) < 1e-3f && fabsf(out[0].pos.x - 1.88f) < 0.06f,
          "uma luz só: toda a emissão, no centro ponderado pela luminância (x = %.3f, esperado 1,88)", n ? out[0].pos.x : 0.0f);
    for (int i = 0; i < N; i++) rgb[i] = v3(0, 0, 0);
    CHECK(fire_lights_cluster(pos, rgb, N, 4, 0.01f, 0, out) == 0, "sem emissão: nenhuma luz");
}

// --- The scene of the parity ------------------------------------------------------------------------------------------------

// A fire: a box of "flame" (a VDB with density 1 over a 0.5 m cube) whose material only emits `strength` x the density,
// orange. Written once.
static bool fl_write_fire(const char* path) {
    VolumeGridSet set;
    memset(&set, 0, sizeof set);
    float h = 1.0f / 16.0f;
    VolumeGrid* dg = volume_set_add(&set, "density", VG_FLOAT, h);
    bool ok = dg != NULL;
    if (ok) {
        dg->xform = mat4_mul(mat4_translate(v3(0.5f * h, 0.5f * h, 0.5f * h)), mat4_scale(v3(h, h, h)));
        dg->grid_class = VG_CLASS_FOG;
        float one = 1.0f;
        for (int k = -4; k < 4; k++)
            for (int j = -4; j < 4; j++)
                for (int i = -4; i < 4; i++) ok = ok && volume_grid_set(dg, i, j, k, &one);
    }
    char err[200] = "";
    VdbWriteOptions wo = { false, true };
    ok = ok && vdb_write(path, &set, &wo, err, (int)sizeof err);
    volume_set_free(&set);
    return ok;
}

#define FL_STRENGTH 40.0f // radiance per meter of the flame (x its color)

// A dark room (floor, back wall), a "character" (a sphere and a cube, light gray) and the fire between them and the
// camera, at the floor. No lamp, a black world: every light on the character comes from the fire. Returns the fire.
static int fl_scene(Scene* s, const char* vdb, int w, int h) {
    scene_init_empty(s);
    int floor_o = scene_add_primitive(s, PRIM_PLANE, v3(0, 0, 0));
    s->objects[floor_o].scale = v3(6, 6, 1);
    int wall = scene_add_primitive(s, PRIM_PLANE, v3(0, 3, 2));
    s->objects[wall].rot = v3(TL_PI * 0.5f, 0, 0);
    s->objects[wall].scale = v3(6, 2, 1);
    int cube = scene_add_primitive(s, PRIM_CUBE, v3(-1.3f, 0.6f, 0.75f));
    s->objects[cube].scale = v3(0.5f, 0.5f, 0.75f);
    scene_add_uv_sphere(s, 48, 24, 0.7f, v3(1.2f, 0.6f, 0.7f));
    add_camera(s, v3(0, -6.5f, 3.0f), v3(TL_DEG2RAD(70.0f), 0, 0), 35.0f);
    s->render.res_x = w, s->render.res_y = h, s->render.res_percent = 100;
    s->render.world_color[0] = s->render.world_color[1] = s->render.world_color[2] = 0.0f;
    s->render.world_strength = 1.0f;
    s->render.view_transform = VIEW_STANDARD;
    s->render.rt.bloom = 0;
    s->render.rt.volumes = 1;
    s->render.rt.final_frames = 64;
    int fire = scene_add_volume_object(s, VOL_SOURCE_FILE, vdb, v3(0.0f, -0.6f, 0.45f), v3(1, 1, 1));
    int m = scene_add_material(s, "Fogo");
    NodeTree* t = s->materials[m].tree;
    nodetree_init(t);
    int out = nodetree_add_node(t, NODE_OUTPUT_MATERIAL, 400, 0);
    int em = nodetree_add_node(t, NODE_EMISSION, 200, 0);
    int at = nodetree_add_node(t, NODE_ATTRIBUTE, 0, 0);
    int mu = nodetree_add_node(t, NODE_MATH, 100, 0);
    snprintf(t->nodes[at].image, sizeof t->nodes[at].image, "density");
    t->nodes[mu].prop[0] = MATH_MULTIPLY;
    t->nodes[mu].in[1][0] = FL_STRENGTH;
    t->nodes[em].in[0][0] = 1.0f, t->nodes[em].in[0][1] = 0.45f, t->nodes[em].in[0][2] = 0.1f;
    nodetree_link(t, at, 2, mu, 0);
    nodetree_link(t, mu, 0, em, 1);
    nodetree_link(t, em, 0, out, 1);
    object_set_material(&s->objects[fire], m);
    scene_evaluate(s, -1);
    return fire;
}

static bool fl_render(Scene* s, bool realtime, int spp, float* out, double* seconds) {
    char err[256] = "";
    double t0 = tl_time_seconds();
    bool ok = false;
    if (realtime) {
        s->render.engine = RENDER_ENGINE_REALTIME;
        RtJob* j = rt_job_start(&g_gpu, s, NULL, err, sizeof err);
        CHECK(j != NULL, "tempo real: render (%s)", err);
        if (j) {
            while (rt_job_step(j)) {
            }
            rt_job_read(j, out, NULL, NULL);
            rt_job_free(j);
            ok = true;
        }
    } else {
        s->render.engine = RENDER_ENGINE_RT;
        s->render.samples = spp;
        GpuRenderJob* job = gpu_render_start(&g_gpu, s, err, sizeof err);
        CHECK(job != NULL, "path tracer (%s)", err);
        if (job) {
            gpu_render_wait(job);
            gpu_render_read(job, out, NULL, NULL);
            gpu_render_free(job);
            ok = true;
        }
    }
    if (seconds) *seconds = tl_time_seconds() - t0;
    return ok;
}

// The Real-Time engine bakes a volume whose material has nodes with a module compiled in a thread; until it is ready
// the volume shows the material's constants (no flame). Renders the scene until the module has baked its volumes (or
// 4 minutes pass); returns the seconds waited.
static double fl_wait_rt_volumes(Scene* s) {
    char err[256] = "";
    double t0 = tl_time_seconds();
    s->render.engine = RENDER_ENGINE_REALTIME;
    for (;;) {
        RtJob* j = rt_job_start(&g_gpu, s, NULL, err, sizeof err);
        if (!j) break;
        while (rt_job_step(j)) {
        }
        bool busy = rt_vol_compiling(rt_job_view(j));
        rt_job_free(j);
        if (!busy || tl_time_seconds() - t0 > 240.0) break;
        tl_sleep_seconds(0.5);
    }
    return tl_time_seconds() - t0;
}

// Mean of the image over the pixels where `mask` (another image: the same scene lit by a lamp, the fire hidden) is lit
// and `skip` (the fire itself, seen directly) is not.
static double fl_region_mean(const float* img, const uint8_t* region, size_t px) {
    double sum = 0.0;
    size_t n = 0;
    for (size_t i = 0; i < px; i++) {
        if (!region[i]) continue;
        sum += (img[i * 3] + img[i * 3 + 1] + img[i * 3 + 2]) / 3.0;
        n++;
    }
    return n ? sum / (double)n : 0.0;
}

// The pixels of the character (the cube and the sphere): the room's floor and wall and every volume hidden, a white
// world, a few samples of the path tracer; what is not black is the character. The scene is put back.
static bool fl_character_mask(Scene* s, uint8_t* mask, size_t px) {
    float* img = malloc(px * 12);
    if (!img) return false;
    bool hidden[64] = { 0 };
    for (int i = 0; i < s->object_count && i < 64; i++) {
        hidden[i] = s->objects[i].hide_render;
        if (i < 2 || s->objects[i].type == OBJ_VOLUME) s->objects[i].hide_render = true; // (fl_scene adds the floor and the wall first)
    }
    float wc[3] = { s->render.world_color[0], s->render.world_color[1], s->render.world_color[2] };
    s->render.world_color[0] = s->render.world_color[1] = s->render.world_color[2] = 1.0f;
    bool ok = fl_render(s, false, 4, img, NULL);
    for (size_t i = 0; ok && i < px; i++) mask[i] = img[i * 3] + img[i * 3 + 1] + img[i * 3 + 2] < 2.9f; // not the white world
    for (int i = 0; i < s->object_count && i < 64; i++) s->objects[i].hide_render = hidden[i];
    s->render.world_color[0] = wc[0], s->render.world_color[1] = wc[1], s->render.world_color[2] = wc[2];
    free(img);
    return ok;
}

typedef struct FireParity {
    double ch_pt, ch_on, ch_off; // mean radiance on the character (the cube and the sphere)
    double pt, rt_on, rt_off; // mean radiance on the character and the room (the fire's own pixels left out)
    double pt_s, rt_s;
    int lights;
    double fire_ms;
    bool ok;
} FireParity;

static FireParity fl_parity(int w, int h, int spp, int count, bool png) {
    FireParity r;
    memset(&r, 0, sizeof r);
    const char* vdb = "tlender_test_firelight.vdb";
    if (!fl_write_fire(vdb)) return r;
    static Scene s;
    int fire = fl_scene(&s, vdb, w, h);
    VolumeData* vd = object_volume(&s, &s.objects[fire]);
    size_t px = (size_t)w * h;
    float* pt = malloc(px * 12);
    float* on = malloc(px * 12);
    float* off = malloc(px * 12);
    float* own = malloc(px * 12);
    uint8_t* region = calloc(px, 1);
    rt_test_device();
    bool ok = pt && on && off && own && region;
    // the fire's own pixels: the path tracer with no bounce shows only the emission seen directly
    int db = s.render.diffuse_bounces, mb = s.render.max_bounces;
    s.render.diffuse_bounces = 0, s.render.max_bounces = 0;
    ok = ok && fl_render(&s, false, 16, own, NULL);
    s.render.diffuse_bounces = db, s.render.max_bounces = mb;
    for (size_t i = 0; ok && i < px; i++) region[i] = own[i * 3] + own[i * 3 + 1] + own[i * 3 + 2] < 1e-4f;
    uint8_t* chr = calloc(px, 1);
    ok = ok && chr && fl_character_mask(&s, chr, px);
    for (size_t i = 0; ok && i < px; i++) chr[i] = chr[i] && region[i];
    ok = ok && fl_render(&s, false, spp, pt, &r.pt_s);
    vd->smoke.fire_light = 1.0f;
    vd->smoke.fire_light_count = (float)count;
    if (ok) fl_wait_rt_volumes(&s); // (the volume's module with nodes compiles in a thread)
    ok = ok && fl_render(&s, true, 0, on, &r.rt_s);
    r.lights = rt_fire_lights_last();
    vd->smoke.fire_light = 0.0f;
    ok = ok && fl_render(&s, true, 0, off, NULL);
    if (ok) {
        r.pt = fl_region_mean(pt, region, px);
        r.rt_on = fl_region_mean(on, region, px);
        r.rt_off = fl_region_mean(off, region, px);
        r.ch_pt = fl_region_mean(pt, chr, px);
        r.ch_on = fl_region_mean(on, chr, px);
        r.ch_off = fl_region_mean(off, chr, px);
        if (png) {
            rt_save_png("firelight_pathtracer.png", pt, w, h);
            rt_save_png("firelight_realtime_on.png", on, w, h);
            rt_save_png("firelight_realtime_off.png", off, w, h);
        }
        // the conversion alone: how long the lights take to make
        vd->smoke.fire_light = 1.0f;
        RtCpuScene c;
        char err[200] = "";
        if (rt_cpu_scene_build(&s, NULL, &c, err, sizeof err)) {
            r.fire_ms = c.fire_ms;
            rt_cpu_scene_free(&c);
        }
    }
    r.ok = ok;
    free(chr);
    free(pt), free(on), free(off), free(own), free(region);
    scene_clear(&s);
    tl_remove_file(vdb);
    return r;
}

static void test_firelight_parity(void) {
    if (!g_gpu_ok) return;
    printf("-- S11: a fogueira ilumina o personagem: Tempo real (luzes do fogo) x path tracer\n");
    FireParity p = fl_parity(160, 90, 1024, 4, getenv("TLENDER_RT_PNG") != NULL);
    CHECK(p.ok, "renders da cena da fogueira");
    if (!p.ok) return;
    double rel = p.ch_pt > 0.0 ? fabs(p.ch_on - p.ch_pt) / p.ch_pt : 1.0;
    double rel_room = p.pt > 0.0 ? fabs(p.rt_on - p.pt) / p.pt : 1.0;
    printf("  luz média no personagem (cubo e esfera): path tracer %.5f; Tempo real %.5f com as luzes do fogo (%.1f%% de diferença) e %.5f sem\n",
           p.ch_pt, p.ch_on, rel * 100.0, p.ch_off);
    printf("  na sala inteira (sem os pixels do próprio fogo): path tracer %.5f; Tempo real %.5f com (%.1f%%) e %.5f sem\n", p.pt, p.rt_on,
           rel_room * 100.0, p.rt_off);
    printf("  %d luzes do fogo, feitas em %.2f ms na conversão; F12 do Tempo real %.2f s, path tracer %.2f s\n", p.lights, p.fire_ms, p.rt_s,
           p.pt_s);
    // (the health panel's line: tests/test_health.c, k_vfx, S11)
    printf("  S11: luz da fogueira no personagem, Tempo real x path tracer = %.1f %% de diferença\n", rel * 100.0);
    CHECK(p.ch_pt > 1e-4, "no path tracer a fogueira ilumina o personagem (%.5f)", p.ch_pt);
    CHECK(p.lights == 4, "a conversão fez as 4 luzes pedidas (%d)", p.lights);
    CHECK(p.ch_off < 0.5 * p.ch_on, "sem a opção o personagem fica bem mais escuro no Tempo real (%.5f x %.5f)", p.ch_off, p.ch_on);
    CHECK(rel < 0.2, "com as luzes do fogo o personagem no Tempo real fica a %.1f%% do path tracer", rel * 100.0);
    CHECK(rel_room < 0.25, "e a sala inteira a %.1f%%", rel_room * 100.0);
}

// The lights' intensity against the emission they stand for: the box emits FL_STRENGTH x color per meter over 0.5 m^3
// cubed (the grid's own soft edge included by the path tracer too).
static void test_firelight_intensity(void) {
    printf("-- S11: a intensidade das luzes é a emissão do volume\n");
    const char* vdb = "tlender_test_firelight_i.vdb";
    CHECK(fl_write_fire(vdb), "VDB do fogo gravado");
    static Scene s;
    int fire = fl_scene(&s, vdb, 64, 36);
    VolumeData* vd = object_volume(&s, &s.objects[fire]);
    s.render.engine = RENDER_ENGINE_REALTIME;
    RtCpuScene c;
    char err[200] = "";
    bool ok = rt_cpu_scene_build(&s, NULL, &c, err, sizeof err);
    CHECK(ok && c.nfire == 0, "opção desligada: nenhuma luz do fogo (%d)", ok ? c.nfire : -1);
    if (ok) rt_cpu_scene_free(&c);
    for (int count = 1; count <= 4; count += 3) {
        vd->smoke.fire_light = 1.0f;
        vd->smoke.fire_light_count = (float)count;
        ok = rt_cpu_scene_build(&s, NULL, &c, err, sizeof err);
        if (!ok) {
            CHECK(false, "conversão (%s)", err);
            break;
        }
        vec3 sum = v3(0, 0, 0), center = v3(0, 0, 0);
        for (int k = 0; k < c.nfire; k++) sum = v3_add(sum, c.fire[k].intensity), center = v3_add(center, v3_scale(c.fire[k].pos, 1.0f / (float)c.nfire));
        // density 1 over 8 voxels of 1/16 m with a linear edge of one voxel: (0.5 m)^3 of emission in all
        float expect = FL_STRENGTH * 0.125f;
        printf("  %d luz(es): intensidade somada %.3f %.3f %.3f (esperado %.3f x a cor 1 / 0,45 / 0,1); centro %.3f %.3f %.3f; %.2f ms\n", c.nfire,
               sum.x, sum.y, sum.z, expect, center.x, center.y, center.z, c.fire_ms);
        CHECK(c.nfire == count, "%d luz(es) pedida(s), %d feita(s)", count, c.nfire);
        CHECK(fabsf(sum.x - expect) < 0.06f * expect && fabsf(sum.y - 0.45f * expect) < 0.06f * expect && fabsf(sum.z - 0.1f * expect) < 0.06f * expect,
              "a soma das luzes é a emissão do volume x o volume (%.3f, esperado %.3f)", sum.x, expect);
        CHECK(v3_len(v3_sub(center, v3(0.0f, -0.6f, 0.45f))) < 0.05f, "no centro do fogo");
        // the lamp records: in free slots after the scene's lamps, kept by an update
        bool changed = false;
        int lit = 0;
        rt_lights_update(&s, &c, c.kf + KD_OFFSET, &changed);
        for (int k = 0; k < c.lamp_cap; k++) lit += c.kf[c.light_off + k * KL_SIZE + KL_STRENGTH] > 0.0f;
        CHECK(lit == count && c.lamp_end >= count, "as luzes ficam nos slots de lâmpada depois de uma atualização (%d acesas)", lit);
        vd->smoke.fire_light = 2.0f;
        rt_cpu_scene_free(&c);
        if (rt_cpu_scene_build(&s, NULL, &c, err, sizeof err)) {
            vec3 s2 = v3(0, 0, 0);
            for (int k = 0; k < c.nfire; k++) s2 = v3_add(s2, c.fire[k].intensity);
            CHECK(fabsf(s2.x - 2.0f * sum.x) < 1e-3f * sum.x, "ganho 2: o dobro da intensidade (%.3f)", s2.x);
            rt_cpu_scene_free(&c);
        }
    }
    // the option changes what the conversion makes: the structure hash follows it
    int* kinds = malloc(sizeof(int) * (size_t)(s.object_count + 1));
    rt_object_kinds(&s, kinds);
    vd->smoke.fire_light = 0.0f;
    uint64_t h0 = rt_structure_hash(&s, kinds);
    vd->smoke.fire_light = 1.0f;
    uint64_t h1 = rt_structure_hash(&s, kinds);
    CHECK(h0 != h1, "ligar a opção converte a cena de novo (o hash da estrutura muda)");
    free(kinds);
    scene_clear(&s);
    tl_remove_file(vdb);
}

static void test_firelight_settings(void) {
    printf("-- S11: a opção (desligada por padrão, só gravada quando usada) e as luzes dos volumes na vista\n");
    SmokeDomain d, r;
    smoke_domain_defaults(&d);
    char list[4096];
    smoke_domain_params(&d, list, sizeof list);
    CHECK(d.fire_light == 0.0f && d.fire_light_count == 4.0f && !strstr(list, "fire_light"), "nasce desligada e fora da lista gravada");
    d.fire_light = 1.5f, d.fire_light_count = 6.0f;
    smoke_domain_params(&d, list, sizeof list);
    smoke_domain_defaults(&r);
    smoke_domain_set_params(&r, list);
    CHECK(r.fire_light == 1.5f && r.fire_light_count == 6.0f, "ida e volta pela lista de parâmetros");
    // the viewport's volumes: one light as before; the next visible lights too, up to 4
    static Scene s;
    scene_init_empty(&s);
    vec3 dir[4], col[4], c0 = v3(0, 0, 1), key = v3(0, 0, 1);
    CHECK(volume_view_lights(&s, c0, key, dir, col) == 1 && dir[0].z == 1.0f, "cena sem luz: a luz da vista");
    int l0 = scene_add_light(&s, v3(2, 0, 1));
    s.objects[l0].light_power_w = 100.0f;
    scene_update_world(&s);
    CHECK(volume_view_lights(&s, c0, key, dir, col) == 1 && dir[0].x > 0.99f, "uma luz: uma, na direção dela");
    vec3 first = col[0];
    int l1 = scene_add_light(&s, v3(-4, 0, 1)); // twice as far, the same power: a quarter of the irradiance
    s.objects[l1].light_power_w = 100.0f;
    scene_add_light(&s, v3(0, -3, 2));
    scene_update_world(&s);
    int n3 = volume_view_lights(&s, c0, key, dir, col);
    float l0lum = 0.2126f * col[0].x + 0.7152f * col[0].y + 0.0722f * col[0].z, l1lum = 0.2126f * col[1].x + 0.7152f * col[1].y + 0.0722f * col[1].z;
    CHECK(n3 == 3 && col[0].x == first.x && dir[1].x < -0.99f, "três luzes: as três iluminam o volume na vista, a primeira como antes");
    CHECK(fabsf(l1lum / l0lum - 0.25f) < 0.01f, "a segunda luz entra pela irradiância dela contra a da primeira (%.3f, esperado 0,25)", l1lum / l0lum);
    scene_add_light(&s, v3(0, 3, 4));
    scene_add_light(&s, v3(1, 3, 4));
    scene_update_world(&s);
    CHECK(volume_view_lights(&s, c0, key, dir, col) == 4, "cinco luzes: as quatro primeiras");
    scene_clear(&s);
}

// The real thing: the Fogueira preset simulated for 24 frames in the same room (the scene's GPU solver), its fire
// material (the Fire node) evaluated by the conversion.
static void test_firelight_campfire(void) {
    if (!g_gpu_ok) return;
    printf("-- S11: a predefinição Fogueira simulada ilumina o personagem (Tempo real x path tracer)\n");
    char err[256] = "";
    SmokeGpu* sg = smoke_gpu_create(g_gpu.gpu, g_gpu.device, g_gpu.queue, g_gpu.family, err, sizeof err);
    if (!sg) {
        printf("  (sem GPU para o solver: %s)\n", err);
        return;
    }
    smoke_gpu_set_default(sg);
    smoke_sim_force_cpu(false);
    const char* vdb = "tlender_test_firelight_c.vdb";
    fl_write_fire(vdb);
    static Scene s;
    int w = 160, h = 90;
    int box = fl_scene(&s, vdb, w, h);
    s.objects[box].hide_render = true; // the room only: the fire is the preset's
    int dom = smoke_preset_apply(&s, smoke_preset_find("campfire"), v3(0.0f, -0.6f, 0.0f), NULL);
    VolumeData* vd = dom >= 0 ? object_volume(&s, &s.objects[dom]) : NULL;
    CHECK(vd != NULL, "predefinição Fogueira");
    if (vd) {
        vd->smoke.max_resolution = 64;
        vd->smoke.voxel_size = 1e-4f;
        if (getenv("TLENDER_FIRE_NODENS")) vd->smoke.look_density = 0.0f; // (debugging: the fire without its smoke)
        for (int f = 1; f <= 24; f++) smoke_scene_goto(&s, f);
        size_t px = (size_t)w * h;
        float* pt = malloc(px * 12);
        float* on = malloc(px * 12);
        float* off = malloc(px * 12);
        float* own = malloc(px * 12);
        uint8_t* region = calloc(px, 1);
        rt_test_device();
        bool ok = pt && on && off && own && region;
        int db = s.render.diffuse_bounces, mb = s.render.max_bounces;
        s.render.diffuse_bounces = 0, s.render.max_bounces = 0;
        ok = ok && fl_render(&s, false, 16, own, NULL);
        s.render.diffuse_bounces = db, s.render.max_bounces = mb;
        for (size_t i = 0; ok && i < px; i++) region[i] = own[i * 3] + own[i * 3 + 1] + own[i * 3 + 2] < 1e-4f;
        uint8_t* chr = calloc(px, 1);
        ok = ok && chr && fl_character_mask(&s, chr, px);
        for (size_t i = 0; ok && i < px; i++) chr[i] = chr[i] && region[i];
        ok = ok && fl_render(&s, false, 1024, pt, NULL);
        vd->smoke.fire_light = 1.0f;
        if (ok) fl_wait_rt_volumes(&s);
        ok = ok && fl_render(&s, true, 0, on, NULL);
        int lights = rt_fire_lights_last();
        vd->smoke.fire_light = 0.0f;
        ok = ok && fl_render(&s, true, 0, off, NULL);
        if (ok) {
            double rp = fl_region_mean(pt, region, px), ro = fl_region_mean(on, region, px);
            double mp = fl_region_mean(pt, chr, px), mo = fl_region_mean(on, chr, px), mf = fl_region_mean(off, chr, px);
            double rel = mp > 0.0 ? fabs(mo - mp) / mp : 1.0;
            printf("  fogueira simulada (quadro 24, 64 células), luz no personagem: path tracer %.5f; Tempo real %.5f com as %d luzes do fogo "
                   "(%.1f%% de diferença) e %.5f sem; na sala inteira %.5f x %.5f\n",
                   mp, mo, lights, rel * 100.0, mf, rp, ro);
            CHECK(mp > 1e-5 && lights >= 1, "a fogueira simulada ilumina a sala no path tracer (%.5f) e vira luzes no Tempo real (%d)", mp, lights);
            CHECK(mo > 3.0 * mf && mo > 1e-5, "com a opção o Tempo real é iluminado pela fogueira (%.5f; sem %.5f)", mo, mf);
            // (measured: the Real-Time engine comes out about 60% brighter; the smoke's absorption around the flames is an
            // estimate from a coarse lattice, and the engine's shadow rays do not cross the volume. A bound, not a goal.)
            CHECK(mo < 2.0 * mp && mo > 0.5 * mp, "Tempo real dentro de um fator 2 do path tracer na fogueira simulada (%.1f%% de diferença)",
                  rel * 100.0);
            if (getenv("TLENDER_RT_PNG")) {
                rt_save_png("firelight_campfire_pathtracer.png", pt, w, h);
                rt_save_png("firelight_campfire_realtime_on.png", on, w, h);
                rt_save_png("firelight_campfire_realtime_off.png", off, w, h);
            }
        }
        free(chr);
        free(pt), free(on), free(off), free(own), free(region);
    }
    scene_clear(&s);
    tl_remove_file(vdb);
    smoke_gpu_set_default(NULL);
    smoke_gpu_destroy(sg);
}

static void test_f2_firelight_all(void) {
    test_firelight_settings();
    test_firelight_cluster();
    test_firelight_intensity();
    test_firelight_parity();
    test_firelight_campfire();
}

// tlender_tests bench-firelight: S11's reference scene at 320 x 180 (the health panel's k_vfx).
static int bench_firelight(void) {
    char err[256] = "";
    if (!g_gpu_ok) g_gpu_ok = test_gpu_device(err, sizeof err);
    if (!g_gpu_ok) {
        printf("bench-firelight: sem GPU (%s)\n", err);
        return 1;
    }
    printf("bench-firelight: %s\n", g_gpu.name);
    for (int count = 1; count <= 8; count *= 2) {
        FireParity p = fl_parity(320, 180, 1024, count, count == 4 && getenv("TLENDER_RT_PNG") != NULL);
        if (!p.ok) return 1;
        double rel = p.ch_pt > 0.0 ? fabs(p.ch_on - p.ch_pt) / p.ch_pt : 1.0;
        printf("  %d luz(es) do fogo, luz no personagem: path tracer %.5f, Tempo real %.5f com (%.1f%%) e %.5f sem; sala inteira %.5f x %.5f; "
               "luzes feitas em %.2f ms; F12 %.2f s x %.2f s\n",
               p.lights, p.ch_pt, p.ch_on, rel * 100.0, p.ch_off, p.pt, p.rt_on, p.fire_ms, p.rt_s, p.pt_s);
        if (count == 4) printf("  S11: luz da fogueira no personagem, Tempo real x path tracer = %.1f %% de diferença\n", rel * 100.0);
    }
    return 0;
}
