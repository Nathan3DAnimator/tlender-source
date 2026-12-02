// S35: motion blur of volumes, particles, hair and instances (RenderSettings.mb_extra; render.c, render_motion.c,
// kernel/kernel_motion.h, kernel/kernel_volume.h, smoke_sim.c, rt_engine.c). Included by test_core.c after
// test_motion.c (mb_key, mb_emissive, mb_profile, mb_streak, MB_RES), test_smoke.c, test_hair.c (th_hair, th_rest),
// test_particles.c (pt_settings, pt_eval) and test_realtime.c (rt_test_device, rt_mean).
//
// The exact cases are a thing moving 1 m in the shutter seen 16 px per m (test_motion.c's streak): an instanced
// collection whose empty moves, and a box of gas with a constant "velocity" grid (the kernel's backward step is exact
// there). Particles, particle instances and hair are checked by how much wider their streak gets and by the energy.

// Columns of a top view whose mean over the rows is above `level`, and the mean of the image's first channel.
static int mbs_width(const float* img, int w, int h, float level) {
    int n = 0;
    for (int x = 0; x < w; x++) {
        double sum = 0.0;
        for (int y = 0; y < h; y++) sum += img[((size_t)y * w + x) * 3];
        if (sum / h > level) n++;
    }
    return n;
}

// The worst difference of a 64 x 64 top view's rows 28..36 to the streak of a 0.5 m box moving 1 m (scaled), away from
// the streak's corners.
static float mbs_streak_error(const float* img, float scale) {
    float prof[MB_RES], worst = 0.0f;
    mb_profile(img, 28, 36, prof);
    for (int x = 0; x < MB_RES; x++) {
        float xm = ((float)x + 0.5f) / 16.0f - 2.0f;
        if (fabsf(fabsf(xm) - 0.75f) < 0.1f || fabsf(fabsf(xm) - 0.25f) < 0.1f) continue;
        worst = fmaxf(worst, fabsf(prof[x] - scale * mb_streak(xm)));
    }
    return worst;
}

static void mbs_scene(Scene* s) {
    empty_scene(s);
    s->render.motion_blur = true;
    s->render.mb_shutter = 1.0f;
    s->render.mb_extra = true;
    s->render.max_bounces = 0;
    s->fps = 24.0f;
}

// --- Collection instances ----------------------------------------------------------------------------------------------

static void test_mbsim_collection(void) {
    printf("-- S35: instância de coleção que se move (rastro analítico, CPU x GPU)\n");
    static Scene s;
    mbs_scene(&s);
    int coll = scene_coll_new(&s, 0, "Quadrado");
    int pl = scene_add_primitive(&s, PRIM_PLANE, v3(0, 0, 0));
    s.objects[pl].scale = v3(0.25f, 0.25f, 1);
    object_set_material(&s.objects[pl], mb_emissive(&s, 1.0f));
    scene_coll_move_object(&s, pl, coll);
    s.colls.items[coll].hide = s.colls.items[coll].hide_render = true; // only the instance shows
    int em = scene_add_empty(&s, v3(0, 0, 0));
    s.objects[em].instance_type = OBJ_INSTANCE_COLLECTION;
    s.objects[em].instance_collection = coll;
    mb_key(&s, em, CH_LOC_X, 1.0f, -1.0f);
    mb_key(&s, em, CH_LOC_X, 3.0f, 1.0f);
    s.frame_current = 2;
    anim_evaluate_scene(&s, 2.0f);
    scene_evaluate(&s, -1);
    RenderCamera cam = cam_down(v3(0, 0, 5), 2.0f, MB_RES, MB_RES);
    s.render.mb_extra = false;
    float* off = cpu_image(&s, &cam, 64);
    s.render.mb_extra = true;
    float* a = cpu_image(&s, &cam, 256);
    float* b = gpu_image(&s, &cam, 256, NULL);
    if (off) {
        float prof[MB_RES];
        mb_profile(off, 28, 36, prof);
        CHECK(prof[32] > 0.95f && prof[MB_RES / 2 + 8] < 0.05f, "sem a opção a instância fica parada (%.3f no meio, %.3f a 0,5 m)", prof[32],
              prof[MB_RES / 2 + 8]);
    }
    const float* imgs[2] = { a, b };
    for (int k = 0; k < 2; k++) {
        if (!imgs[k]) continue;
        float e = mbs_streak_error(imgs[k], 1.0f);
        printf("  %s: rastro da instância contra o analítico: pior diferença %.3f (de 0,5 no meio)\n", k ? "GPU" : "CPU", e);
        CHECK(e < 0.04f, "%s: o rastro da instância segue o analítico (pior %.3f)", k ? "GPU" : "CPU", e);
        if (off) {
            float m0 = image_mean(off, MB_RES, MB_RES), m1 = image_mean(imgs[k], MB_RES, MB_RES);
            CHECK(fabsf(m1 - m0) < 0.02f * m0, "%s: a energia se mantém (%.5f, parada %.5f)", k ? "GPU" : "CPU", m1, m0);
        }
    }
    if (a && b) {
        float ma = image_mean(a, MB_RES, MB_RES), mb = image_mean(b, MB_RES, MB_RES);
        CHECK(fabsf(ma - mb) < 0.01f * ma, "CPU x GPU: %.5f / %.5f", ma, mb);
    }
    free(off), free(a), free(b);
    scene_clear(&s);
}

// --- Volumes -----------------------------------------------------------------------------------------------------------

// A 0.5 m box of density 1 (8^3 voxels of 1/16 m) with a "velocity" grid of (speed, 0, 0) m/s around it, emitting 2 per
// meter: seen from above it is 1 where the box is.
static bool mbs_write_box(const char* path, float speed) {
    VolumeGridSet set;
    memset(&set, 0, sizeof set);
    float h = 1.0f / 16.0f;
    VolumeGrid* dg = volume_set_add(&set, "density", VG_FLOAT, h);
    VolumeGrid* vg = dg ? volume_set_add(&set, "velocity", VG_VEC3, h) : NULL;
    bool ok = vg != NULL;
    if (ok) {
        dg = volume_set_find(&set, "density"); // (the set may have grown)
        mat4 x = mat4_mul(mat4_translate(v3(0.5f * h, 0.5f * h, 0.5f * h)), mat4_scale(v3(h, h, h))); // voxel centers
        dg->xform = vg->xform = x;
        dg->grid_class = vg->grid_class = VG_CLASS_FOG;
        float one = 1.0f, vel[3] = { speed, 0.0f, 0.0f };
        for (int k = -4; k < 4; k++)
            for (int j = -4; j < 4; j++)
                for (int i = -4; i < 4; i++) ok = ok && volume_grid_set(dg, i, j, k, &one);
        for (int k = -8; k < 8; k++)
            for (int j = -8; j < 8; j++)
                for (int i = -16; i < 16; i++) ok = ok && volume_grid_set(vg, i, j, k, vel);
    }
    char err[200] = "";
    VdbWriteOptions wo = { false, true };
    ok = ok && vdb_write(path, &set, &wo, err, (int)sizeof err);
    volume_set_free(&set);
    return ok;
}

static int mbs_volume_scene(Scene* s, const char* path) {
    mbs_scene(s);
    int o = scene_add_volume_object(s, VOL_SOURCE_FILE, path, v3(0, 0, 0), v3(1, 1, 1));
    int m = scene_add_material(s, "Gás");
    NodeTree* t = s->materials[m].tree;
    nodetree_init(t);
    int out = nodetree_add_node(t, NODE_OUTPUT_MATERIAL, 400, 0);
    int em = nodetree_add_node(t, NODE_EMISSION, 200, 0);
    int at = nodetree_add_node(t, NODE_ATTRIBUTE, 0, 0);
    int mu = nodetree_add_node(t, NODE_MATH, 100, 0);
    snprintf(t->nodes[at].image, sizeof t->nodes[at].image, "density");
    t->nodes[mu].prop[0] = MATH_MULTIPLY;
    t->nodes[mu].in[1][0] = 2.0f;
    nodetree_link(t, at, 2, mu, 0);
    nodetree_link(t, mu, 0, em, 1);
    nodetree_link(t, em, 0, out, 1);
    object_set_material(&s->objects[o], m);
    s->frame_current = 2;
    scene_evaluate(s, -1);
    return o;
}

static void test_mbsim_volume(void) {
    printf("-- S35: volume com grade de velocidade (rastro analítico, CPU x GPU)\n");
    const char* path = "tlender_test_mbsim_box.vdb";
    CHECK(mbs_write_box(path, 24.0f), "VDB com density e velocity gravado"); // 24 m/s at 24 fps: 1 m per frame
    static Scene s;
    mbs_volume_scene(&s, path);
    RenderCamera cam = cam_down(v3(0, 0, 5), 2.0f, MB_RES, MB_RES);
    s.render.motion_blur = false;
    float* still = cpu_image(&s, &cam, 64);
    s.render.motion_blur = true;
    s.render.mb_extra = false;
    float* off = cpu_image(&s, &cam, 64);
    s.render.mb_extra = true;
    float* a = cpu_image(&s, &cam, 256);
    float* b = gpu_image(&s, &cam, 256, NULL);
    float prof[MB_RES], unit = 1.0f; // (the marching step integrates the 0.5 m of gas a little short)
    if (still) {
        mb_profile(still, 28, 36, prof);
        unit = prof[32];
        CHECK(fabsf(unit - 1.0f) < 0.06f, "parado: a caixa emite 1 vista de cima (%.3f)", unit);
    }
    if (still && off) {
        double d = 0.0;
        for (int i = 0; i < MB_RES * MB_RES * 3; i++) d = fmax(d, fabs((double)still[i] - off[i]));
        CHECK(d < 0.08, "com desfoque e sem a opção o volume fica como parado (maior diferença %.3f)", d);
    }
    const float* imgs[2] = { a, b };
    for (int k = 0; k < 2; k++) {
        if (!imgs[k]) continue;
        float e = mbs_streak_error(imgs[k], unit);
        printf("  %s: rastro do gás contra o analítico: pior diferença %.3f (de %.3f no meio)\n", k ? "GPU" : "CPU", e, 0.5f * unit);
        CHECK(e < 0.06f, "%s: o rastro do gás segue o analítico (0,5 no meio, rampas de 16 px; pior %.3f)", k ? "GPU" : "CPU", e);
        if (still) {
            float m0 = image_mean(still, MB_RES, MB_RES), m1 = image_mean(imgs[k], MB_RES, MB_RES);
            CHECK(fabsf(m1 - m0) < 0.03f * m0, "%s: a energia se mantém (%.5f, parado %.5f)", k ? "GPU" : "CPU", m1, m0);
        }
    }
    if (a && b) {
        float ma = image_mean(a, MB_RES, MB_RES), mb = image_mean(b, MB_RES, MB_RES);
        CHECK(fabsf(ma - mb) < 0.015f * ma, "CPU x GPU: %.5f / %.5f", ma, mb);
    }
    free(still), free(off), free(a), free(b);
    scene_clear(&s);
    tl_remove_file(path);
}

// --- The smoke simulation's own velocity ---------------------------------------------------------------------------------

static void test_mbsim_smoke(bool gpu_solver) {
    printf("-- S35: fumaça simulada (solver da %s): a grade de velocidade do quadro vivo e o desfoque no render\n", gpu_solver ? "GPU" : "CPU");
    char gerr[256] = "";
    SmokeGpu* sg = gpu_solver && g_gpu_ok ? smoke_gpu_create(g_gpu.gpu, g_gpu.device, g_gpu.queue, g_gpu.family, gerr, sizeof gerr) : NULL;
    if (gpu_solver && !sg) {
        printf("  (sem GPU para o solver: %s)\n", gerr);
        return;
    }
    smoke_gpu_set_default(sg);
    smoke_sim_force_cpu(sg == NULL);
    static Scene s;
    int dom = smoke_test_scene(&s, false); // a 2 m domain (voxel 1/16 m), a sphere emitter low in it
    s.render.world_color[0] = s.render.world_color[1] = s.render.world_color[2] = 0.0f;
    s.render.filter_type = PIXEL_FILTER_BOX;
    s.render.filter_width = 1.0f;
    s.render.motion_blur = true;
    s.render.mb_extra = true;
    s.render.max_bounces = 0;
    s.fps = 24.0f;
    int m = scene_add_material(&s, "Fumaça");
    NodeTree* t = s.materials[m].tree;
    nodetree_init(t);
    int out = nodetree_add_node(t, NODE_OUTPUT_MATERIAL, 400, 0);
    int emn = nodetree_add_node(t, NODE_EMISSION, 200, 0);
    int at = nodetree_add_node(t, NODE_ATTRIBUTE, 0, 0);
    snprintf(t->nodes[at].image, sizeof t->nodes[at].image, "density");
    nodetree_link(t, at, 2, emn, 1);
    nodetree_link(t, emn, 0, out, 1);
    object_set_material(&s.objects[dom], m);
    for (int f = 1; f <= 24; f++) smoke_scene_goto(&s, f);
    const VolumeGridSet* set = volume_object_grids(&s, dom);
    CHECK(set && volume_set_find(set, "density") && !volume_set_find(set, "velocity"), "sem pedir: só as grades de sempre (sem velocity)");
    smoke_sim_want_velocity(true);
    set = volume_object_grids(&s, dom);
    const VolumeGrid* vg = set ? volume_set_find(set, "velocity") : NULL;
    CHECK(vg && volume_grid_components(vg) == 3 && vg->leaf_count > 0, "pedindo: a grade velocity do quadro vivo (%d folhas)",
          vg ? vg->leaf_count : 0);
    double up = 0.0;
    int nv = 0;
    for (int l = 0; vg && l < vg->leaf_count; l++)
        for (int c = 0; c < VG_LEAF_VOXELS; c++)
            if (vg->leaves[l].active[c >> 6] >> (c & 63) & 1ull) up += vg->leaves[l].values[c * 3 + 2], nv++;
    // the object's space is [-1, 1] over the 2 m domain: 1 unit = 1 m here
    printf("  velocidade média para cima onde há fumaça: %.3f m/s em %d voxels\n", nv ? up / nv : 0.0, nv);
    CHECK(nv > 100 && up / (nv ? nv : 1) > 0.05, "a fumaça sobe: velocidade média para cima positiva (%.3f m/s)", nv ? up / nv : 0.0);
    smoke_sim_want_velocity(false);
    // The render, seen from the side: with the option the plume differs from the still one and keeps its energy
    RenderCamera cam = cam_down(v3(0, 0, 5), 1.2f, 48, 48);
    cam.pos = v3(0, -5, 1.0f);
    cam.fwd = v3(0, 1, 0);
    cam.up = v3(0, 0, 1);
    s.render.mb_shutter = 4.0f; // a long shutter: the plume moves about a voxel per frame
    s.render.mb_extra = false;
    float* off = cpu_image(&s, &cam, 64);
    s.render.mb_extra = true;
    float* a = cpu_image(&s, &cam, 64);
    float* b = gpu_image(&s, &cam, 64, NULL);
    if (off && a) {
        double d = 0.0, m0 = image_mean(off, 48, 48), m1 = image_mean(a, 48, 48);
        for (int i = 0; i < 48 * 48 * 3; i++) d += fabs((double)off[i] - a[i]);
        d /= 48 * 48 * 3;
        printf("  render da pluma: média %.5f sem a opção, %.5f com (diferença média por pixel %.5f)\n", m0, m1, d);
        CHECK(d > 0.01 * m0, "com a opção a pluma sai borrada (diferença média %.5f, média da imagem %.5f)", d, m0);
        CHECK(fabs(m1 - m0) < 0.15 * m0, "a energia fica perto (%.5f x %.5f)", m1, m0);
    }
    if (a && b) {
        float ma = image_mean(a, 48, 48), mb = image_mean(b, 48, 48);
        CHECK(fabsf(ma - mb) < 0.03f * ma, "CPU x GPU: %.5f / %.5f", ma, mb);
    }
    free(off), free(a), free(b);
    // A frame read back from the cache has no velocity (the solver's live state is another frame)
    smoke_scene_goto(&s, 12);
    smoke_sim_want_velocity(true);
    set = volume_object_grids(&s, dom);
    CHECK(set && !volume_set_find(set, "velocity"), "quadro do cache: sem velocity (fica sem desfoque)");
    smoke_sim_want_velocity(false);
    scene_clear(&s);
    smoke_gpu_set_default(NULL);
    smoke_sim_force_cpu(false);
    if (sg) smoke_gpu_destroy(sg);
}

// --- Particles ---------------------------------------------------------------------------------------------------------

// 40 particles born at frame 1 on a small plane whose normal is +X, leaving at `speed` m/s with no forces.
static int mbs_particles(Scene* s, float speed, int render_type, int inst_obj) {
    int em = scene_add_primitive(s, PRIM_PLANE, v3(-0.5f, 0, 0));
    s->objects[em].rot = v3(0, TL_PI * 0.5f, 0);
    s->objects[em].scale = v3(0.4f, 0.4f, 1);
    s->objects[em].hide_render = true;
    object_set_material(&s->objects[em], mb_emissive(s, 1.0f));
    scene_update_world(s);
    int sys = particles_add_system(s, em);
    ParticleSettings* ps = pt_settings(s, sys);
    ps->count = 40;
    ps->frame_start = ps->frame_end = 1.0f;
    ps->lifetime = 200.0f;
    ps->normal_factor = speed;
    ps->factor_random = 0.0f;
    ps->particle_size = 0.03f;
    ps->size_random = 0.0f;
    ps->weights.gravity = 0.0f;
    ps->render_type = render_type;
    if (render_type == PART_RENDER_OBJECT) {
        ps->instance_object = inst_obj;
        ps->instance_scale = 1.0f;
    }
    particles_touch(s, sys);
    return sys;
}

static void test_mbsim_particles(void) {
    printf("-- S35: partículas (esferas e objetos instanciados) pela velocidade, CPU x GPU\n");
    for (int kind = 0; kind < 2; kind++) {
        static Scene s;
        mbs_scene(&s);
        int inst = -1;
        if (kind == 1) {
            inst = scene_add_primitive(&s, PRIM_ICO_SPHERE, v3(0, 40, 0)); // (out of the view; the instances are the particles')
            s.objects[inst].scale = v3(1, 1, 1);
            object_set_material(&s.objects[inst], mb_emissive(&s, 1.0f));
            s.objects[inst].hide_render = true;
        }
        float speed = 12.0f; // m/s: 0.5 m per frame at 24 fps
        int sys = mbs_particles(&s, speed, kind ? PART_RENDER_OBJECT : PART_RENDER_HALO, inst);
        pt_eval(&s, 3);
        const ParticleRuntime* rt = particles_runtime_peek(&s, sys);
        double vx = 0.0, x = 0.0;
        for (int p = 0; rt && p < rt->count; p++) vx += rt->vel[(size_t)p * 4], x += rt->pos[(size_t)p * 4];
        if (rt && rt->count) vx /= rt->count, x /= rt->count;
        CHECK(rt && rt->alive == 40 && fabs(vx - speed) < 0.05 * speed, "40 partículas a %.2f m/s em x (média em x = %.3f m)", vx, x);
        RenderCamera cam = cam_down(v3((float)x, 0, 5), 2.0f, 128, 128); // 32 px per m
        s.render.motion_blur = false;
        float* still = cpu_image(&s, &cam, 64);
        s.render.motion_blur = true;
        s.render.mb_extra = false;
        float* off = cpu_image(&s, &cam, 64);
        s.render.mb_extra = true;
        float* a = cpu_image(&s, &cam, 128);
        float* b = gpu_image(&s, &cam, 128, NULL);
        const char* what = kind ? "instâncias" : "esferas";
        if (still && off && a) {
            int w0 = mbs_width(still, 128, 128, 1e-4f), w1 = mbs_width(off, 128, 128, 1e-4f), w2 = mbs_width(a, 128, 128, 1e-4f);
            float m0 = image_mean(still, 128, 128), m2 = image_mean(a, 128, 128);
            // the shutter is one frame: 0.5 m = 16 px more
            printf("  %s: largura do rastro %d px parado, %d px sem a opção, %d px com (esperado +16 px); média %.5f / %.5f\n", what, w0, w1,
                   w2, m0, m2);
            CHECK(abs(w1 - w0) <= 1, "%s: sem a opção ficam paradas (%d x %d px)", what, w1, w0);
            CHECK(abs((w2 - w0) - 16) <= 3, "%s: o rastro cresce o que a velocidade anda no obturador (%d px, esperado 16)", what, w2 - w0);
            CHECK(fabsf(m2 - m0) < 0.06f * m0, "%s: a energia se mantém (%.5f, paradas %.5f)", what, m2, m0);
        }
        if (a && b) {
            float ma = image_mean(a, 128, 128), mb = image_mean(b, 128, 128);
            int wa = mbs_width(a, 128, 128, 1e-4f), wb = mbs_width(b, 128, 128, 1e-4f);
            CHECK(fabsf(ma - mb) < 0.02f * ma && abs(wa - wb) <= 1, "%s: CPU x GPU: média %.5f / %.5f, largura %d / %d px", what, ma, mb, wa, wb);
        }
        free(still), free(off), free(a), free(b);
        scene_clear(&s);
    }
}

// --- Hair ----------------------------------------------------------------------------------------------------------------

// 1 - the image (the hair is dark against a white world and a plane that emits the same white).
static void mbs_invert(float* img, int n) {
    for (int i = 0; img && i < n * 3; i++) img[i] = 1.0f - img[i];
}

static void test_mbsim_hair(void) {
    printf("-- S35: hair numa superfície que se move, CPU x GPU\n");
    static Scene s;
    mbs_scene(&s);
    s.render.world_color[0] = s.render.world_color[1] = s.render.world_color[2] = 1.0f;
    s.render.world_strength = 1.0f;
    int pl = scene_add_primitive(&s, PRIM_PLANE, v3(0, 0, 0)), ho;
    s.objects[pl].scale = v3(0.25f, 0.25f, 1);
    object_set_material(&s.objects[pl], mb_emissive(&s, 1.0f)); // the plane is not seen against the world: only the hair is
    scene_update_world(&s);
    Hair* h = th_hair(&s, pl, HAIR_PRESET_EMPTY, &ho);
    const Mesh* m = th_rest(&s, h);
    hair_grow_guides(h, m, 30, 0.2f, 4, -1.0f, 0.0f, 5u);
    h->count = 600;
    h->radius_root = 0.004f;
    h->radius_tip = 0.002f;
    h->segments_render = 4;
    h->color[0] = 0.05f, h->color[1] = 0.02f, h->color[2] = 0.01f;
    hair_changed(h);
    mb_key(&s, pl, CH_LOC_X, 1.0f, -1.0f);
    mb_key(&s, pl, CH_LOC_X, 3.0f, 1.0f);
    s.frame_current = 2;
    anim_evaluate_scene(&s, 2.0f);
    scene_evaluate(&s, -1);
    RenderCamera cam = cam_down(v3(0, 0, 5), 2.0f, 128, 128); // 32 px per m
    cam.pos = v3(0, -5, 0.1f); // from the front: the strands stand on the plane, which is seen edge on
    cam.fwd = v3(0, 1, 0);
    cam.up = v3(0, 0, 1);
    s.render.motion_blur = false;
    float* still = cpu_image(&s, &cam, 64);
    s.render.motion_blur = true;
    s.render.mb_extra = false;
    float* off = cpu_image(&s, &cam, 64);
    s.render.mb_extra = true;
    float* a = cpu_image(&s, &cam, 128);
    float* b = gpu_image(&s, &cam, 128, NULL);
    mbs_invert(still, 128 * 128), mbs_invert(off, 128 * 128), mbs_invert(a, 128 * 128), mbs_invert(b, 128 * 128);
    if (still && off && a) {
        int w0 = mbs_width(still, 128, 128, 2e-3f), w1 = mbs_width(off, 128, 128, 2e-3f), w2 = mbs_width(a, 128, 128, 2e-3f);
        float m0 = image_mean(still, 128, 128), m2 = image_mean(a, 128, 128);
        printf("  hair (o que ele escurece): largura %d px parado, %d px sem a opção, %d px com (esperado +32 px); média %.5f / %.5f\n", w0, w1, w2, m0, m2);
        CHECK(w0 > 8 && abs(w1 - w0) <= 1, "sem a opção o hair fica parado (%d x %d px)", w1, w0);
        CHECK(abs((w2 - w0) - 32) <= 4, "o rastro do hair cresce 1 m (%d px, esperado 32)", w2 - w0);
        CHECK(fabsf(m2 - m0) < 0.08f * m0, "a energia se mantém (%.5f, parado %.5f)", m2, m0);
    }
    if (a && b) {
        float ma = image_mean(a, 128, 128), mb = image_mean(b, 128, 128);
        CHECK(fabsf(ma - mb) < 0.03f * ma, "CPU x GPU: %.5f / %.5f", ma, mb);
    }
    // the scene is back as it was after the capture at the sub-frames
    CHECK(fabsf(s.objects[pl].loc.x - 0.0f) < 1e-5f && s.frame_current == 2, "a cena volta ao quadro depois da captura");
    free(still), free(off), free(a), free(b);
    scene_clear(&s);
}

// --- The file ------------------------------------------------------------------------------------------------------------

static void test_mbsim_file(void) {
    printf("-- S35: a opção no .tlend (só quando ligada)\n");
    static Scene s, r;
    scene_init_default(&s);
    const char* pa = "tlender_test_mbsim_a.tlend";
    const char* pb = "tlender_test_mbsim_b.tlend";
    char err[256] = "";
    View3D v;
    view3d_init(&v);
    CHECK(!s.render.mb_extra, "a opção nasce desligada");
    CHECK(scene_save_file(&s, &v, pa, err, sizeof err), "salvar sem a opção: %s", err);
    s.render.motion_blur = true;
    s.render.mb_extra = true;
    CHECK(scene_save_file(&s, &v, pb, err, sizeof err), "salvar com a opção: %s", err);
    FILE* f = fopen(pa, "rb");
    bool has = false;
    char line[4096];
    while (f && fgets(line, sizeof line, f)) has = has || strstr(line, "mbextra") != NULL;
    if (f) fclose(f);
    CHECK(!has, "arquivo sem a opção: nenhuma linha nova (cena antiga grava igual)");
    CHECK(scene_load_file(&r, &v, pb, err, sizeof err) && r.render.mb_extra && r.render.motion_blur, "ida e volta com a opção ligada");
    scene_clear(&r);
    CHECK(scene_load_file(&r, &v, pa, err, sizeof err) && !r.render.mb_extra, "ida e volta sem a opção");
    scene_clear(&r);
    scene_clear(&s);
    tl_remove_file(pa);
    tl_remove_file(pb);
}

// --- The Real-Time engine's final render -----------------------------------------------------------------------------------

// The studio of the Real-Time engine's tests with something a simulation moves (object `thing`, or particle system
// `psys`), rendered by the engine's final render (the shutter sampled one image at a time, the scene converted at each
// one's moment) and by the path tracer. What the thing changes in each image (against the same render without it) is
// compared: how many columns it touches (its streak) and how much it changes in all.
static bool mbs_rt_image(Scene* s, bool realtime, float* out) {
    char err[256] = "";
    if (realtime) {
        s->render.engine = RENDER_ENGINE_REALTIME;
        RtJob* j = rt_job_start(&g_gpu, s, NULL, err, sizeof err);
        CHECK(j != NULL, "tempo real: render (%s)", err);
        if (!j) return false;
        rt_job_set_scene_motion(j, s);
        while (rt_job_step(j)) {
        }
        rt_job_read(j, out, NULL, NULL);
        rt_job_free(j);
        return true;
    }
    s->render.engine = RENDER_ENGINE_RT;
    s->render.samples = 256;
    GpuRenderJob* job = gpu_render_start(&g_gpu, s, err, sizeof err);
    CHECK(job != NULL, "path tracer (%s)", err);
    if (!job) return false;
    gpu_render_wait(job);
    gpu_render_read(job, out, NULL, NULL);
    gpu_render_free(job);
    return true;
}

// |a - b| per pixel (mean of the channels) into a (as its three channels); returns the sum.
static double mbs_diff(float* a, const float* b, size_t px) {
    double sum = 0.0;
    for (size_t i = 0; i < px; i++) {
        float d = (fabsf(a[i * 3] - b[i * 3]) + fabsf(a[i * 3 + 1] - b[i * 3 + 1]) + fabsf(a[i * 3 + 2] - b[i * 3 + 2])) / 3.0f;
        a[i * 3] = a[i * 3 + 1] = a[i * 3 + 2] = d;
        sum += d;
    }
    return sum;
}

static void mbs_rt_compare(const char* name, Scene* s, int thing, int psys, int expect_px) {
    int w = s->render.res_x, h = s->render.res_y;
    size_t px = (size_t)w * h;
    // RT without the thing, RT without the option, RT with it, path tracer without the thing, with the option, without it
    float* img[6];
    bool ok = true;
    for (int k = 0; k < 6; k++) ok = (img[k] = malloc(px * 12)) != NULL && ok;
    rt_test_device();
    double sec[2] = { 0.0, 0.0 };
    // a first render thrown away: a volume with nodes shows a constant medium until its module is compiled (a thread)
    if (ok && thing >= 0) {
        s->render.mb_extra = true;
        mbs_rt_image(s, true, img[0]);
        tl_sleep_seconds(1.0);
    }
    for (int k = 0; ok && k < 6; k++) {
        bool hidden = k == 0 || k == 3;
        if (thing >= 0) s->objects[thing].hide_render = hidden;
        if (psys >= 0) s->particles.systems[psys].show_render = s->particles.systems[psys].show_viewport = !hidden;
        s->render.mb_extra = k == 2 || k == 4;
        double t0 = tl_time_seconds();
        ok = mbs_rt_image(s, k < 3, img[k]);
        if (k == 1 || k == 2) sec[k - 1] = tl_time_seconds() - t0;
    }
    if (ok) {
        if (getenv("TLENDER_RT_PNG")) {
            char f[128];
            snprintf(f, sizeof f, "mbsim_%s_rt_on.png", name), rt_save_png(f, img[2], w, h);
            snprintf(f, sizeof f, "mbsim_%s_rt_off.png", name), rt_save_png(f, img[1], w, h);
            snprintf(f, sizeof f, "mbsim_%s_pt.png", name), rt_save_png(f, img[4], w, h);
        }
        double d_off = mbs_diff(img[1], img[0], px), d_on = mbs_diff(img[2], img[0], px), d_pt = mbs_diff(img[4], img[3], px);
        double d_pt_off = mbs_diff(img[5], img[3], px);
        // the streak: the columns above a third of each image's own strongest column (shadows and bounces change the rest
        // a little, and the engines differ in how much the thing changes the image even when it stands still)
        int wd[6] = { 0 };
        for (int k = 1; k < 6; k++) {
            float level = 0.0f;
            for (int x = 0; x < w; x++) {
                double col = 0.0;
                for (int y = 0; y < h; y++) col += img[k][((size_t)y * w + x) * 3];
                level = fmaxf(level, (float)(col / h) / 3.0f);
            }
            wd[k] = k == 3 ? 0 : mbs_width(img[k], w, h, level);
        }
        int w_off = wd[1], w_on = wd[2], w_pt = wd[4], w_pt_off = wd[5];
        printf("  %s: largura do rastro: Tempo real %d px sem a opção, %d px com; path tracer %d px sem, %d px com\n", name, w_off, w_on,
               w_pt_off, w_pt);
        // (the health panel's line: tests/test_health.c, k_vfx, S35)
        printf("  S35 %s: rastro no F12 do Tempo real = %d px (path tracer %d px)\n", name, w_on, w_pt);
        printf("  %s: quanto ela muda na imagem (soma): Tempo real %.2f sem, %.2f com; path tracer %.2f sem, %.2f com; F12 de %d quadros: %.2f s sem, %.2f s com\n",
               name, d_off, d_on, d_pt_off, d_pt, s->render.rt.final_frames, sec[0], sec[1]);
        (void)expect_px;
        CHECK(abs(w_on - w_pt) < abs(w_off - w_pt), "tempo real: %s: com a opção o rastro do F12 fica mais perto do path tracer (%d px; sem %d px; path tracer %d px)",
              name, w_on, w_off, w_pt);
        CHECK(abs(w_on - w_pt) <= 4 + w_pt / 8, "tempo real x path tracer: %s: o mesmo rastro (%d x %d px)", name, w_on, w_pt);
        // the two engines already differ a little on the thing standing still (the volume's shadow on the floor): the blur
        // must not add to that
        double r_off = d_off / d_pt_off, r_on = d_on / d_pt;
        printf("  %s: Tempo real / path tracer no que a coisa muda na imagem: %.2f parada, %.2f com o desfoque\n", name, r_off, r_on);
        // relative to the ratio standing still: 0.26's Real-Time engine shows emissive surfaces that are no lights (the halo
        // particles) in its glossy reflections, as the path tracer does, and both ratios grew by the same 27% (0.72 -> 0.91
        // standing still, 0.93 -> 1.18 blurred; 1.29 x 1.30 between them): the absolute gap of 0.25 had been set at 0.72
        CHECK(fabs(r_on - r_off) < 0.35 * r_off, "tempo real x path tracer: %s: a proporção entre os motores não muda com o desfoque (%.2f x %.2f)", name,
              r_on, r_off);
    }
    for (int k = 0; k < 6; k++) free(img[k]);
}

static void mbs_rt_settings(Scene* s) {
    s->fps = 24.0f;
    s->frame_current = 2;
    s->render.motion_blur = true;
    s->render.mb_shutter = 1.0f;
    s->render.rt.motion_blur = 1;
    s->render.rt.volumes = 1;
    s->render.rt.final_frames = 64;
    s->render.rt.bloom = 0;
    s->render.view_transform = VIEW_STANDARD;
}

static void test_mbsim_realtime(void) {
    if (!g_gpu_ok) return;
    printf("-- S35: render final do Tempo real (o obturador amostrado quadro a quadro) contra o path tracer\n");
    static Scene s;
    // the gas: a box of smoke crossing the studio at 1 m per frame
    const char* path = "tlender_test_mbsim_rt.vdb";
    CHECK(mbs_write_box(path, 24.0f), "VDB com density e velocity gravado");
    rt_build_studio(&s, 160, 90);
    mbs_rt_settings(&s);
    int o = scene_add_volume_object(&s, VOL_SOURCE_FILE, path, v3(0.0f, -2.0f, 0.9f), v3(1, 1, 1)); // over the white floor
    int m = mat_new(&s, "Fumaça");
    NodeTree* t = s.materials[m].tree;
    int out = nadd(t, NODE_OUTPUT_MATERIAL), pv = nadd(t, NODE_PRINCIPLED_VOLUME);
    nset(t, pv, 0, 0.05f, 0.05f, 0.05f); // dark smoke against the lit studio
    t->nodes[pv].in[2][0] = 20.0f; // density (times the grid)
    nlink(t, pv, 0, out, 1);
    object_set_material(&s.objects[o], m);
    scene_evaluate(&s, -1);
    mbs_rt_compare("volume", &s, o, -1, 16);
    scene_clear(&s);
    tl_remove_file(path);
    // particles: emissive spheres crossing the studio
    rt_build_studio(&s, 160, 90);
    mbs_rt_settings(&s);
    int sys = mbs_particles(&s, 12.0f, PART_RENDER_HALO, -1);
    ParticleSettings* ps = pt_settings(&s, sys);
    ps->particle_size = 0.08f;
    s.objects[s.particles.systems[sys].object].loc = v3(-0.6f, 0.0f, 1.8f);
    scene_update_world(&s);
    particles_touch(&s, sys);
    pt_eval(&s, 3);
    s.frame_current = 3;
    mbs_rt_compare("partículas", &s, -1, sys, 10);
    scene_clear(&s);
}

// Rows of an image (its first channel) whose mean is above a third of the strongest row's.
static int mbs_height(const float* img, int w, int h) {
    double best = 0.0;
    for (int y = 0; y < h; y++) {
        double sum = 0.0;
        for (int x = 0; x < w; x++) sum += img[((size_t)y * w + x) * 3];
        if (sum / w > best) best = sum / w;
    }
    int n = 0;
    for (int y = 0; y < h; y++) {
        double sum = 0.0;
        for (int x = 0; x < w; x++) sum += img[((size_t)y * w + x) * 3];
        if (sum / w > best / 3.0) n++;
    }
    return n;
}

// Water: a ball of liquid falling in its domain (test_liquid.c's scene), frame 6. Its surface carries the "velocity"
// attribute, which the path tracers already blurred by; with the option the Real-Time engine's final render moves the
// surface along it at each accumulated frame's moment. Measured on what the water changes in each image (against the
// same render without it): how many rows it touches (it falls: the streak is vertical).
static void test_mbsim_water(void) {
    if (!g_gpu_ok) return;
    printf("-- S35: água (superfície de líquido com velocidade) no render final do Tempo real contra o path tracer\n");
    static Scene s;
    int dom = lqt_scene(&s, 24);
    for (int f = 2; f <= 6; f++) lqt_goto(&s, f);
    const Mesh* dm = object_eval_mesh(&s, &s.objects[dom]);
    const MeshAttr* va = dm ? mesh_attr_find(dm, "velocity") : NULL;
    double vz = 0.0;
    for (uint32_t v = 0; va && v < va->count; v++) vz += va->data[v * 3 + 2];
    if (va && va->count) vz /= va->count;
    CHECK(va != NULL && va->comps == 3 && vz < -0.5, "a superfície da água tem velocidade e está caindo (média em z %.2f m/s)", vz);
    s.fps = 24.0f;
    s.render.motion_blur = true;
    s.render.mb_shutter = 4.0f; // a long shutter: the ball falls about 8 cm per frame here
    s.render.rt.motion_blur = 1;
    s.render.rt.final_frames = 64;
    s.render.rt.bloom = 0;
    s.render.view_transform = VIEW_STANDARD;
    s.render.res_x = 320, s.render.res_y = 180, s.render.res_percent = 100;
    int w = 320, h = 180;
    size_t px = (size_t)w * h;
    float* img[6]; // RT without the water, RT without the option, RT with it, path tracer without the water, with the blur, RT again
    bool ok = true;
    for (int k = 0; k < 5; k++) ok = (img[k] = malloc(px * 12)) != NULL && ok;
    rt_test_device();
    for (int k = 0; ok && k < 5; k++) {
        s.objects[dom].hide_render = k == 0 || k == 3;
        s.render.mb_extra = k == 2 || k == 4;
        ok = mbs_rt_image(&s, k < 3, img[k]);
    }
    s.objects[dom].hide_render = false;
    if (ok) {
        if (getenv("TLENDER_RT_PNG")) {
            rt_save_png("mbsim_agua_rt_on.png", img[2], w, h);
            rt_save_png("mbsim_agua_rt_off.png", img[1], w, h);
            rt_save_png("mbsim_agua_pt.png", img[4], w, h);
        }
        mbs_diff(img[1], img[0], px), mbs_diff(img[2], img[0], px), mbs_diff(img[4], img[3], px);
        int h_off = mbs_height(img[1], w, h), h_on = mbs_height(img[2], w, h), h_pt = mbs_height(img[4], w, h);
        printf("  linhas que a água muda na imagem (320 x 180, obturador de 4 quadros): Tempo real %d sem a opção e %d com; path tracer %d\n", h_off,
               h_on, h_pt);
        printf("  S35 água: rastro no F12 do Tempo real = %d linhas (path tracer %d linhas)\n", h_on, h_pt);
        CHECK(h_on > h_off, "tempo real: com a opção a água fica borrada no F12 (%d linhas; sem %d)", h_on, h_off);
        CHECK(abs(h_on - h_pt) < abs(h_off - h_pt), "tempo real: com a opção fica mais perto do path tracer (%d x %d linhas; sem %d)", h_on, h_pt,
              h_off);
        CHECK(abs(h_on - h_pt) <= 4 + h_pt / 6, "tempo real x path tracer: o mesmo rastro da água (%d x %d linhas)", h_on, h_pt);
    } else {
        CHECK(false, "renders da água");
    }
    for (int k = 0; k < 5; k++) free(img[k]);
    scene_clear(&s);
}

// tlender_tests bench-mbsim: S35's reference scene (the Real-Time engine's final render against the path tracer).
static int bench_mbsim(void) {
    char err[256] = "";
    if (!g_gpu_ok) g_gpu_ok = test_gpu_device(err, sizeof err);
    if (!g_gpu_ok) {
        printf("bench-mbsim: sem GPU (%s)\n", err);
        return 1;
    }
    printf("bench-mbsim: %s\n", g_gpu.name);
    test_mbsim_realtime();
    test_mbsim_water();
    return g_failed ? 1 : 0;
}

static void test_f2_mbsim_all(void) {
    const char* only = getenv("TLENDER_MBSIM_ONLY"); // one part (debugging): file, collection, volume, smoke, particles, hair, realtime, water
#define MBS_PART(name) (!only || strcmp(only, name) == 0)
    if (MBS_PART("file")) test_mbsim_file();
    if (MBS_PART("collection")) test_mbsim_collection();
    if (MBS_PART("volume")) test_mbsim_volume();
    if (MBS_PART("smoke")) test_mbsim_smoke(false);
    if (MBS_PART("smoke")) test_mbsim_smoke(true);
    if (MBS_PART("particles")) test_mbsim_particles();
    if (MBS_PART("hair")) test_mbsim_hair();
    if (MBS_PART("realtime")) test_mbsim_realtime();
    if (MBS_PART("water")) test_mbsim_water();
#undef MBS_PART
}
